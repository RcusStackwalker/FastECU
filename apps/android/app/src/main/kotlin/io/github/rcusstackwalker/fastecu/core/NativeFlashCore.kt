package io.github.rcusstackwalker.fastecu.core

import io.github.rcusstackwalker.fastecu.adapter.BytePipe

/** The real core, through JNI. */
class NativeFlashCore internal constructor(private val version: () -> Int) : FlashCore {
    constructor() : this(NativeCore::apiVersion)

    override fun openRun(pipe: BytePipe, host: ReadHost): CoreRun {
        val found = version()
        check(found == NativeCore.API_VERSION) { "core interface $found, expected ${NativeCore.API_VERSION}" }
        return NativeRun(pipe, host)
    }
}

private class NativeRun(private val pipe: BytePipe, private val host: ReadHost) : CoreRun, NativeCallbacks {
    private val lock = Any()
    private var session = NativeCore.create(this).also { check(it != 0L) { "the core refused the session" } }
    private var reading = false
    private var rom: ByteArray? = null
    private var error = ReadResult.Failed(CoreError.INTERNAL, "")

    override fun read(rom: ColtRom): ReadResult {
        val session =
            synchronized(lock) {
                check(session != 0L && !reading) { "closed, or already reading" }
                reading = true
                session
            }
        try {
            return when (NativeCore.read(session, rom.protocolId)) {
                OUTCOME_SUCCESS -> this.rom?.let { ReadResult.Success(it) } ?: error
                OUTCOME_CANCELLED -> ReadResult.Cancelled
                else -> error
            }
        } finally {
            synchronized(lock) { reading = false }
        }
    }

    // The lock keeps the session alive during the call. The core never waits in
    // cancel, so this cannot hold up a read that is ending.
    override fun cancel() =
        synchronized(lock) {
            if (session != 0L) {
                NativeCore.cancel(session)
            }
        }

    override fun close() =
        synchronized(lock) {
            check(!reading) { "closed during a read" }
            if (session != 0L) {
                NativeCore.destroy(session)
                session = 0L
            }
        }

    override fun pipeRead(buffer: ByteArray, timeoutMs: Int) = pipe.read(buffer, timeoutMs)

    override fun pipeWrite(data: ByteArray, timeoutMs: Int) = pipe.write(data, timeoutMs)

    override fun onLog(level: Int, text: String) = host.onLog(level, text)

    override fun onProgress(phase: String, index: Int, count: Int, done: Int, total: Int) =
        host.onProgress(Progress(phase, index, count, done, total))

    override fun onPrompt(kind: Int, arguments: Array<String>) =
        host.onPrompt(kind, arguments.toList().chunked(2).associate { (key, value) -> key to value })

    override fun onRom(rom: ByteArray) {
        this.rom = rom
    }

    override fun onError(kind: Int, detail: String) {
        error = ReadResult.Failed(kind, detail)
    }

    private companion object {
        // FE_OUTCOME_ values.
        const val OUTCOME_SUCCESS = 0
        const val OUTCOME_CANCELLED = 1
    }
}
