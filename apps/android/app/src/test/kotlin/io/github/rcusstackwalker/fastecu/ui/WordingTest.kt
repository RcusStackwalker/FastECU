package io.github.rcusstackwalker.fastecu.ui

import io.github.rcusstackwalker.fastecu.R
import io.github.rcusstackwalker.fastecu.core.ColtRom
import io.github.rcusstackwalker.fastecu.core.CoreError
import io.github.rcusstackwalker.fastecu.run.Job
import io.github.rcusstackwalker.fastecu.run.RomFile
import io.github.rcusstackwalker.fastecu.run.RunState
import java.time.LocalDateTime
import org.junit.Assert.assertEquals
import org.junit.Test

class WordingTest {
    private val read = Job.Read(ColtRom.KIB_512)
    private val write = Job.Write(RomFile.of("a.bin", ByteArray(384 * 1024))!!)

    @Test
    fun anUnpluggedAdapterHasItsOwnAdvice() =
        assertEquals(R.string.failed_disconnected, failureText(RunState.Failed(read, CoreError.DISCONNECTED, "")))

    @Test
    fun everyOtherErrorSaysTheEcuWasNotChanged() {
        for (error in listOf(0, 1, 2, 4, 5, 6, 7, 99, -1)) {
            assertEquals("error $error", R.string.failed_other, failureText(RunState.Failed(read, error, "")))
        }
    }

    @Test
    fun aWriteThatFailedBeforeItsEraseSaysSo() {
        for (error in 0..7) {
            assertEquals("error $error", R.string.failed_write, failureText(RunState.Failed(write, error, "")))
        }
    }

    @Test
    fun theSuggestedNameTellsSizeAndTime() =
        assertEquals("colt-512k-20261228-0905.bin", suggestedName(512, LocalDateTime.of(2026, 12, 28, 9, 5)))

    @Test
    fun theProgressBarIsBounded() {
        assertEquals(0f, fraction(0, 0))
        assertEquals(0.5f, fraction(5, 10))
        assertEquals(1f, fraction(11, 10))
    }
}
