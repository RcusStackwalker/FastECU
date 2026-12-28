package io.github.rcusstackwalker.fastecu.run

import io.github.rcusstackwalker.fastecu.core.ColtRom
import io.github.rcusstackwalker.fastecu.core.Progress

/** What the screen shows. */
sealed interface RunState {
    data object Idle : RunState

    /** Waits for [RunController.answerStart]. */
    data class ConfirmStart(val rom: ColtRom) : RunState

    /** [progress] is null until the core reports some. */
    data class Running(val progress: Progress?, val cancelling: Boolean) : RunState

    /** The ROM itself is in [RunController.rom]. */
    data class ReadDone(val sizeKib: Int, val sha256: String, val saved: Boolean) : RunState

    data object Cancelled : RunState

    /** [error] is one of `CoreError`. */
    data class Failed(val error: Int, val detail: String) : RunState
}
