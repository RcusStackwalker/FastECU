package io.github.rcusstackwalker.fastecu.adapter

import android.app.PendingIntent
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.hardware.usb.UsbConstants
import android.hardware.usb.UsbDevice
import android.hardware.usb.UsbDeviceConnection
import android.hardware.usb.UsbEndpoint
import android.hardware.usb.UsbInterface
import android.hardware.usb.UsbManager
import android.hardware.usb.UsbRequest
import android.os.Build
import androidx.core.content.ContextCompat
import java.io.IOException
import java.nio.ByteBuffer
import java.util.concurrent.TimeoutException
import kotlinx.coroutines.flow.MutableStateFlow

/** An OpenPort 2.0 on the phone's USB port. Lives as long as the app. */
class UsbAdapterSource(private val context: Context) : AdapterSource {
    // Null on a phone that cannot act as a USB host.
    private val manager: UsbManager? = context.getSystemService(UsbManager::class.java)

    @Volatile private var open: OpenDevice? = null

    override val label = "OpenPort 2.0"
    override val state = MutableStateFlow(AdapterState.ABSENT)

    private val receiver =
        object : BroadcastReceiver() {
            override fun onReceive(context: Context, intent: Intent) = refresh()
        }

    init {
        val events =
            IntentFilter(ACTION_PERMISSION).apply {
                addAction(UsbManager.ACTION_USB_DEVICE_ATTACHED)
                addAction(UsbManager.ACTION_USB_DEVICE_DETACHED)
            }
        ContextCompat.registerReceiver(context, receiver, events, ContextCompat.RECEIVER_NOT_EXPORTED)
        refresh()
    }

    override fun requestAccess() {
        val device = find() ?: return
        // Mutable, because Android adds its answer to this intent. Naming the
        // package keeps other apps from receiving it.
        val mutable = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) PendingIntent.FLAG_MUTABLE else 0
        val answer =
            PendingIntent.getBroadcast(
                context,
                0,
                Intent(ACTION_PERMISSION).setPackage(context.packageName),
                mutable,
            )
        manager?.requestPermission(device, answer)
    }

    override fun open(): BytePipe {
        val device = find() ?: throw IOException("no OpenPort on the USB port")
        if (manager?.hasPermission(device) != true) {
            throw IOException("no permission to use the OpenPort")
        }
        val connection = manager.openDevice(device) ?: throw IOException("the OpenPort did not open")
        try {
            val link = UsbDeviceLink(connection, device)
            open = OpenDevice(device.deviceName, link)
            return UsbPipe(link)
        } catch (e: IOException) {
            connection.close()
            throw e
        }
    }

    private fun find(): UsbDevice? = manager?.deviceList?.values?.find { interfacesOf(it) != null }

    private fun refresh() {
        val device = find()
        // A read in progress must hear at once that its adapter is gone.
        open?.takeIf { manager?.deviceList?.containsKey(it.name) != true }?.let {
            it.link.stop()
            open = null
        }
        state.value =
            when {
                device == null -> AdapterState.ABSENT
                manager?.hasPermission(device) == true -> AdapterState.READY
                else -> AdapterState.NEEDS_ACCESS
            }
    }

    private class OpenDevice(val name: String, val link: UsbLink)

    private companion object {
        const val ACTION_PERMISSION = "io.github.rcusstackwalker.fastecu.USB_PERMISSION"
    }
}

private fun UsbDevice.interfaces() = (0 until interfaceCount).map(::getInterface)

private fun UsbInterface.bulkEndpoint(direction: Int): UsbEndpoint? =
    (0 until endpointCount).map(::getEndpoint).find {
        it.type == UsbConstants.USB_ENDPOINT_XFER_BULK && it.direction == direction
    }

private fun interfacesOf(device: UsbDevice): OpenPortInterfaces? =
    openPortInterfaces(
        device.vendorId,
        device.productId,
        device.interfaces().map {
            InterfaceInfo(
                it.id,
                it.interfaceClass,
                bulkIn = it.bulkEndpoint(UsbConstants.USB_DIR_IN) != null,
                bulkOut = it.bulkEndpoint(UsbConstants.USB_DIR_OUT) != null,
            )
        },
    )

/** An opened OpenPort. Takes over [connection] unless the constructor throws. */
private class UsbDeviceLink(private val connection: UsbDeviceConnection, device: UsbDevice) : UsbLink {
    private val ids = interfacesOf(device) ?: throw IOException("not an OpenPort")
    private val control = device.interfaces().first { it.id == ids.control }
    private val data = device.interfaces().first { it.id == ids.data }
    private val input = data.bulkEndpoint(UsbConstants.USB_DIR_IN)!!
    private val output = data.bulkEndpoint(UsbConstants.USB_DIR_OUT)!!
    private val request = UsbRequest()
    private val buffer = ByteBuffer.allocateDirect(READ_SIZE)

    @Volatile private var stopped = false
    private var closed = false

    init {
        // Force: the phone's own serial driver may hold them.
        if (!connection.claimInterface(control, true) || !connection.claimInterface(data, true)) {
            throw IOException("the OpenPort is in use")
        }
        // What a computer sends when it opens the port. The adapter ignores the
        // speed; the desktop driver asks for the same one.
        send(SET_LINE_CODING, 0, byteArrayOf(0xC0.toByte(), 0x12, 0, 0, 0, 0, 8)) // 4800 baud, 8N1
        send(SET_CONTROL_LINE_STATE, DTR or RTS, ByteArray(0))
        if (!request.initialize(connection, input)) {
            throw IOException("cannot read from the OpenPort")
        }
    }

    private fun send(command: Int, value: Int, payload: ByteArray) {
        val sent =
            connection.controlTransfer(
                REQUEST_TO_INTERFACE,
                command,
                value,
                control.id,
                payload,
                payload.size,
                CONTROL_TIMEOUT_MS,
            )
        if (sent < 0) {
            throw IOException("the OpenPort refused its setup")
        }
    }

    override fun receive(): ByteArray? {
        buffer.clear()
        if (stopped || !request.queue(buffer)) {
            return null
        }
        while (!stopped) {
            try {
                // Null is an error, which is how an unplugged device ends it.
                connection.requestWait(WAIT_MS) ?: return null
                buffer.flip()
                return ByteArray(buffer.remaining()).also(buffer::get)
            } catch (_: TimeoutException) {
                // Still queued. The limit only makes sure that stop() is noticed.
            }
        }
        return null
    }

    override fun send(data: ByteArray, offset: Int, length: Int, timeoutMs: Int): Int =
        if (stopped) -1 else connection.bulkTransfer(output, data, offset, minOf(length, WRITE_SIZE), timeoutMs)

    // An unplug can stop the link just as the end of a read closes it. On
    // Android 10, cancelling a closed request uses freed memory.
    @Synchronized
    override fun stop() {
        stopped = true
        if (!closed) {
            request.cancel()
        }
    }

    @Synchronized
    override fun close() {
        stopped = true
        closed = true
        request.close()
        connection.releaseInterface(data)
        connection.releaseInterface(control)
        connection.close()
    }

    private companion object {
        const val READ_SIZE = 4096
        const val WRITE_SIZE = 16384
        const val WAIT_MS = 500L
        const val CONTROL_TIMEOUT_MS = 1000

        // USB CDC, "PSTN Subclass": class requests to the control interface.
        const val REQUEST_TO_INTERFACE = 0x21
        const val SET_LINE_CODING = 0x20
        const val SET_CONTROL_LINE_STATE = 0x22
        const val DTR = 1
        const val RTS = 2
    }
}
