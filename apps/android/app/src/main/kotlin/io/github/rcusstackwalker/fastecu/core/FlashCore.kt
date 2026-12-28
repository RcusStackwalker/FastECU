package io.github.rcusstackwalker.fastecu.core

import io.github.rcusstackwalker.fastecu.adapter.BytePipe
import java.io.Closeable

/** The two Colt ROM sizes the core reads. */
enum class ColtRom(val protocolId: String, val sizeKib: Int) {
    KIB_384("mitsu_ecu_m32r_can", 384),
    KIB_512("mitsu_ecu_m32r_can_512kb", 512),
}

/** A run has [count] phases, numbered from 1; [done] of [total] counts within one. */
data class Progress(val phase: String, val index: Int, val count: Int, val done: Int, val total: Int)

/** Called on the thread that runs [CoreRun.read]. */
interface ReadHost {
    fun onLog(level: Int, text: String)

    fun onProgress(progress: Progress)

    /** Blocks until answered; true accepts. An unknown [kind] must be declined. */
    fun onPrompt(kind: Int, arguments: Map<String, String>): Boolean
}

sealed interface ReadResult {
    class Success(val rom: ByteArray) : ReadResult

    /** Cancelled, or the operator declined to start. */
    data object Cancelled : ReadResult

    /** [error] is an `FE_ERROR_` value, listed in [CoreError]. */
    data class Failed(val error: Int, val detail: String) : ReadResult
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
    fun openRun(pipe: BytePipe, host: ReadHost): CoreRun
}

/** One read. It has no way to write to an ECU. */
interface CoreRun : Closeable {
    /** Blocks until the read ends. An exception thrown by the pipe or host ends it and is rethrown here. */
    fun read(rom: ColtRom): ReadResult

    /** Stops the read, or the next one. May be called from any thread, also after [close]. */
    fun cancel()

    /** Must not be called during [read]. */
    override fun close()
}
