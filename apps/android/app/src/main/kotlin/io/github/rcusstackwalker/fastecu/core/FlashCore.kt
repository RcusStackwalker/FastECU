package io.github.rcusstackwalker.fastecu.core

import io.github.rcusstackwalker.fastecu.adapter.BytePipe
import java.io.Closeable

/** The two Colt ROM sizes the core reads and writes. */
enum class ColtRom(val protocolId: String, val sizeKib: Int) {
    KIB_384("mitsu_ecu_m32r_can", 384),
    KIB_512("mitsu_ecu_m32r_can_512kb", 512),
}

/** A run has [count] phases, numbered from 1; [done] of [total] counts within one. */
data class Progress(val phase: String, val index: Int, val count: Int, val done: Int, val total: Int)

/** Called on the thread that runs [CoreRun.read] or [CoreRun.write]. */
interface RunHost {
    fun onLog(level: Int, text: String)

    fun onProgress(progress: Progress)

    /** Blocks until answered; true accepts. An unknown [kind] must be declined. */
    fun onPrompt(kind: Int, arguments: Map<String, String>): Boolean
}

sealed interface RunResult {
    class Read(val rom: ByteArray) : RunResult

    data object Written : RunResult

    /** Cancelled, or the operator declined a question. */
    data object Cancelled : RunResult

    /** [error] is an `FE_ERROR_` value, listed in [CoreError]. */
    data class Failed(val error: Int, val detail: String) : RunResult
}

/** The `FE_ERROR_` values of `fastecu_core.h`. */
object CoreError {
    const val INVALID_CONFIG = 1
    const val TIMEOUT = 2
    const val DISCONNECTED = 3
    const val BAD_RESPONSE = 4
    const val CANCELLED = 5
    const val UNSUPPORTED = 6
    const val INTERNAL = 7
}

/** The `FE_PROMPT_` values of `fastecu_core.h`. */
object CorePrompt {
    const val BEGIN = 1
    const val COLT_ERASE = 2
}

fun interface FlashCore {
    /** The caller opens [pipe] before this and closes it after the run. */
    fun openRun(pipe: BytePipe, host: RunHost): CoreRun
}

/** Blocks until each run ends. An exception thrown by the pipe or host ends a run and is rethrown. */
interface CoreRun : Closeable {
    fun read(rom: ColtRom): RunResult

    /** [file] is a whole ROM file. The core corrects the checksum of a copy, and asks before it erases. */
    fun write(rom: ColtRom, file: ByteArray): RunResult

    /** Stops the run, or the next one. May be called from any thread, also after [close]. */
    fun cancel()

    /** Must not be called during a run. */
    override fun close()
}
