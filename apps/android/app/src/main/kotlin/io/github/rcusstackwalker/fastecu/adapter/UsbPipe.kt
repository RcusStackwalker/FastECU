package io.github.rcusstackwalker.fastecu.adapter

import java.util.concurrent.LinkedBlockingQueue
import java.util.concurrent.TimeUnit
import kotlin.concurrent.thread

/**
 * Reads on a thread of its own, all the time. Android's simple USB read can lose
 * data when it times out, and reports a timeout and an unplugged device alike.
 */
class UsbPipe(private val link: UsbLink) : BytePipe {
    private val received = LinkedBlockingQueue<ByteArray>()
    private var leftover = NOTHING
    private var ended = false
    private var closed = false

    private val reader =
        thread(name = "usb-reader", isDaemon = true) {
            try {
                while (true) {
                    val data = link.receive() ?: break
                    if (data.isNotEmpty()) {
                        received.put(data)
                    }
                }
            } finally {
                received.put(END)
            }
        }

    override fun read(buffer: ByteArray, timeoutMs: Int): Int {
        if (leftover.isEmpty() && !ended) {
            leftover = received.poll(timeoutMs.toLong(), TimeUnit.MILLISECONDS) ?: return 0
            ended = leftover === END
        }
        if (ended) {
            return -1
        }
        val count = minOf(buffer.size, leftover.size)
        leftover.copyInto(buffer, endIndex = count)
        leftover = leftover.copyOfRange(count, leftover.size)
        return count
    }

    override fun write(data: ByteArray, timeoutMs: Int): Boolean {
        val deadline = System.nanoTime() + TimeUnit.MILLISECONDS.toNanos(timeoutMs.toLong())
        var offset = 0
        while (offset < data.size) {
            // Rounded up, because 0 means no limit to Android.
            val remainingMs = (deadline - System.nanoTime() + 999_999) / 1_000_000
            if (remainingMs <= 0) {
                return false
            }
            val sent = link.send(data, offset, data.size - offset, remainingMs.toInt())
            if (sent < 0) {
                return false
            }
            offset += sent
        }
        return true
    }

    override fun close() {
        if (!closed) {
            closed = true
            link.stop()
            reader.join()
            link.close()
        }
    }

    private companion object {
        val NOTHING = ByteArray(0)
        val END = ByteArray(0) // told apart by identity
    }
}
