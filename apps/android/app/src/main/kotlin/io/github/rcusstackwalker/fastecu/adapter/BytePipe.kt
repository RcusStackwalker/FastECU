package io.github.rcusstackwalker.fastecu.adapter

import java.io.Closeable

/** Raw bytes to and from an adapter, whatever carries them. Used by one thread at a time, except [close]. */
interface BytePipe : Closeable {
    /** Bytes read, 0 on timeout, -1 when disconnected. */
    fun read(buffer: ByteArray, timeoutMs: Int): Int

    /** False unless every byte was accepted. */
    fun write(data: ByteArray, timeoutMs: Int): Boolean
}
