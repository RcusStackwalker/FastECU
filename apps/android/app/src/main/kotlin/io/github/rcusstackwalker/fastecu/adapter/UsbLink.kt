package io.github.rcusstackwalker.fastecu.adapter

import java.io.Closeable

/** The two USB pipes of an adapter's data interface. */
interface UsbLink : Closeable {
    /** Waits for data. Null once the adapter is gone or after [stop]. */
    fun receive(): ByteArray?

    /** How many bytes were accepted, or -1. */
    fun send(data: ByteArray, offset: Int, length: Int, timeoutMs: Int): Int

    /** Ends a waiting [receive], from any thread. */
    fun stop()

    /** Must not be called while [receive] waits. */
    override fun close()
}
