package io.github.rcusstackwalker.fastecu.core

import io.github.rcusstackwalker.fastecu.adapter.BytePipe

/** The real core, through JNI. */
class NativeFlashCore internal constructor(private val version: () -> Int) : FlashCore {
    constructor() : this(NativeCore::apiVersion)

    override fun openRun(pipe: BytePipe, host: RunHost): CoreRun {
        val found = version()
        check(found == NativeCore.API_VERSION) { "core interface $found, expected ${NativeCore.API_VERSION}" }
        return NativeRun(pipe, host)
    }
}

private class NativeRun(private val pipe: BytePipe, private val host: RunHost) : CoreRun, NativeCallbacks {
    private val lock = Any()
    private var session = NativeCore.create(this).also { check(it != 0L) { "the core refused the session" } }
    private var running = false
    private var rom: ByteArray? = null
    private var error = RunResult.Failed(CoreError.INTERNAL, "")

    override fun read(rom: ColtRom) =
        run({ NativeCore.read(it, rom.protocolId) }) { this.rom?.let { RunResult.Read(it) } ?: error }

    override fun write(rom: ColtRom, file: ByteArray) =
        run({ NativeCore.write(it, rom.protocolId, file) }) { RunResult.Written }

    private fun run(call: (Long) -> Int, success: () -> RunResult): RunResult {
        val session =
            synchronized(lock) {
                check(session != 0L && !running) { "closed, or already running" }
                running = true
                session
            }
        try {
            return when (call(session)) {
                OUTCOME_SUCCESS -> success()
                OUTCOME_CANCELLED -> RunResult.Cancelled
                else -> error
            }
        } finally {
            synchronized(lock) { running = false }
        }
    }

    // The lock keeps the session alive during the call. The core never waits in
    // cancel, so this cannot hold up a run that is ending.
    override fun cancel() =
        synchronized(lock) {
            if (session != 0L) {
                NativeCore.cancel(session)
            }
        }

    override fun close() =
        synchronized(lock) {
            check(!running) { "closed during a run" }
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
        error = RunResult.Failed(kind, detail)
    }

    private companion object {
        // FE_OUTCOME_ values.
        const val OUTCOME_SUCCESS = 0
        const val OUTCOME_CANCELLED = 1
    }
}
