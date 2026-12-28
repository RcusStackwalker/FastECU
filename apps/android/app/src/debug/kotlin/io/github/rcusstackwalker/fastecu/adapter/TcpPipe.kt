package io.github.rcusstackwalker.fastecu.adapter

import java.io.IOException
import java.net.InetSocketAddress
import java.net.Socket
import java.net.SocketTimeoutException

/** An adapter behind `apps/wire_server`. Debug builds only. */
class TcpPipe(host: String, port: Int) : BytePipe {
    private val socket = Socket()

    init {
        try {
            socket.tcpNoDelay = true
            socket.connect(InetSocketAddress(host, port), CONNECT_TIMEOUT_MS)
        } catch (e: IOException) {
            socket.close()
            throw e
        }
    }

    override fun read(buffer: ByteArray, timeoutMs: Int): Int =
        try {
            socket.soTimeout = timeoutMs
            socket.getInputStream().read(buffer)
        } catch (_: SocketTimeoutException) {
            0
        } catch (_: IOException) {
            -1
        }

    override fun write(data: ByteArray, timeoutMs: Int): Boolean =
        try {
            socket.getOutputStream().write(data)
            true
        } catch (_: IOException) {
            false
        }

    override fun close() = socket.close()

    private companion object {
        const val CONNECT_TIMEOUT_MS = 2000
    }
}
