package io.github.rcusstackwalker.fastecu.run

import io.github.rcusstackwalker.fastecu.core.Progress

enum class SaveState {
    NOT_SAVED,
    SAVING,

    /** The last attempt failed. The ROM is still in the app. */
    FAILED,
    SAVED,
}

/** What the screen shows. */
sealed interface RunState {
    data object Idle : RunState

    /** Waits for [RunController.answer]. */
    data class ConfirmStart(val job: Job) : RunState

    /**
     * Waits for [RunController.answer]: may the ECU be erased and [file] be written?
     * [arguments] are those of `FE_PROMPT_COLT_ERASE`.
     */
    data class ConfirmErase(val file: RomFile, val checksumCorrected: Boolean, val arguments: Map<String, String>) :
        RunState

    /**
     * [progress] is null until the core reports some. Once [erased], the ECU does
     * not work until a write has finished.
     */
    data class Running(val job: Job, val progress: Progress?, val cancelling: Boolean, val erased: Boolean) : RunState

    /** The ROM itself is in [RunController.rom]. */
    data class ReadDone(val sizeKib: Int, val sha256: String, val save: SaveState) : RunState

    data class WriteDone(val file: RomFile) : RunState

    /** The ECU was not changed. */
    data class Cancelled(val job: Job) : RunState

    /** The ECU was not changed. [error] is one of `CoreError`. */
    data class Failed(val job: Job, val error: Int, val detail: String) : RunState

    /**
     * An ECU that may be erased, and the ROM to write to it. [file] is null when
     * the app's copy is damaged, [reason] when the write was cancelled or the app
     * was ended.
     */
    data class NeedsWrite(val file: RomFile?, val reason: Failed?) : RunState {
        /** A smaller ROM would leave the end of the flash erased, and nothing would report it. */
        fun allows(job: Job) = job is Job.Write && job.file.bytes.size >= (file?.bytes?.size ?: 0)
    }
}
