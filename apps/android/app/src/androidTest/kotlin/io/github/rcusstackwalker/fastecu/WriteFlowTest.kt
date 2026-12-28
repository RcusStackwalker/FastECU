package io.github.rcusstackwalker.fastecu

import android.app.Activity
import android.app.NotificationManager
import android.content.Intent
import android.net.Uri
import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.isEnabled
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import io.github.rcusstackwalker.fastecu.core.NativeFlashCore
import io.github.rcusstackwalker.fastecu.run.LastRead
import io.github.rcusstackwalker.fastecu.run.PendingWrite
import io.github.rcusstackwalker.fastecu.run.RunController
import io.github.rcusstackwalker.fastecu.run.RunState
import java.io.File
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class WriteFlowTest : AppTest() {
    private companion object {
        const val KEEPS = 29103
        const val DISCONNECTS_ONCE = 29104
        const val SLOW = 29105

        const val WRITE_TIMEOUT_MS = 60_000L
        const val ERASE = "Erase the ECU and write this ROM?"
        const val NEEDS_WRITE = "The write did not finish."
    }

    private val file = File(context.cacheDir, "new.bin")
    private val rom = TestRom.edited(512)

    private fun pick(bytes: ByteArray, button: String = "Write ROM…") {
        file.writeBytes(bytes)
        answerPicker(Intent.ACTION_OPEN_DOCUMENT, Activity.RESULT_OK, Uri.fromFile(file))
        press(button)
    }

    private fun startWriting(port: Int) {
        choose(port)
        pick(rom)
        confirm()
    }

    private fun confirm() {
        answer("Use only a bench or spare ECU", "Continue")
        acceptErase()
    }

    /** The button works only after a moment, so that nobody presses it unread. */
    private fun acceptErase() {
        waitForText(ERASE)
        val button = hasText("Erase and write") and isEnabled()
        screen.waitUntil(SCREEN_TIMEOUT_MS) { screen.onAllNodes(button).fetchSemanticsNodes().isNotEmpty() }
        screen.onNode(button).performClick()
    }

    /** Reads the simulated ECU through the app. */
    private fun flash(port: Int): ByteArray {
        startReading(port)
        waitForText("Read 512 KiB", READ_TIMEOUT_MS)
        return controller.rom()!!.also { controller.dismiss(controller.state.value) }
    }

    private fun assertWritten(port: Int) {
        waitForText("The ROM was written.", WRITE_TIMEOUT_MS)
        press("Close")
        assertArrayEquals(TestRom.flashAfterWriting(TestRom.balanced(rom)), flash(port))
    }

    @Test
    fun writesAPickedRom() {
        choose(KEEPS)
        pick(rom)
        answer("Use only a bench or spare ECU", "Continue")
        waitForText(ERASE)
        assertTrue(shows("new.bin"))
        assertTrue(shows("Bytes 0x8000 to 0x80000 are erased"))
        assertTrue(shows("The checksum of this file was wrong"))
        acceptErase()
        assertWritten(KEEPS)
    }

    @Test
    fun decliningTheEraseChangesNothing() {
        choose(SLOW)
        pick(TestRom.balanced(rom))
        answer("Use only a bench or spare ECU", "Continue")
        waitForText(ERASE)
        assertFalse(shows("The checksum of this file was wrong"))
        screen.onNodeWithText("Cancel").performClick()
        waitForText("The write was cancelled. The ECU was not changed.")
    }

    @Test
    fun anUnplugAfterTheEraseIsRecovered() {
        startWriting(DISCONNECTS_ONCE)
        waitForText(NEEDS_WRITE, WRITE_TIMEOUT_MS)
        assertFalse(shows("not changed"))
        file.delete() // the app must not need it any more

        // What the next launch finds, should Android end the app now.
        val folder = context.noBackupFilesDir
        val restarted = RunController(NativeFlashCore(), LastRead(folder), PendingWrite(folder)) { it.run() }
        assertArrayEquals(rom, (restarted.state.value as RunState.NeedsWrite).file?.bytes)

        press("Write again")
        confirm()
        assertWritten(DISCONNECTS_ONCE)
    }

    @Test
    fun stoppingAnErasedEcuAsksFirst() {
        startWriting(SLOW)
        waitForProgress()
        press("Cancel")
        answer("The ECU may already be erased.", "Keep writing")
        waitForProgress(more = 1)

        press("Cancel")
        answer("The ECU may already be erased.", "Stop")
        waitForText(NEEDS_WRITE)

        assertTrue(shows("The ECU may be erased"))
        pick(ByteArray(384 * 1024), "Write another ROM…")
        waitForText("This file is smaller than the ROM")
        assertTrue(controller.state.value is RunState.NeedsWrite)

        press("Close")
        answer("Close only if this ECU works", "Go back")
        assertTrue(controller.state.value is RunState.NeedsWrite)
        press("Close")
        waitForText("Close only if")
        screen.onNodeWithText("Close anyway").performClick()
        screen.waitUntil(SCREEN_TIMEOUT_MS) { controller.state.value == RunState.Idle }
    }

    @Test
    fun theNotificationOffersNoCancelOnceErased() {
        startWriting(SLOW)
        waitForProgress()
        val manager = context.getSystemService(NotificationManager::class.java)
        screen.waitUntil(SCREEN_TIMEOUT_MS) {
            manager.activeNotifications.singleOrNull()?.notification?.extras?.getInt("android.progress") != 0
        }
        val notification = manager.activeNotifications.single().notification
        assertNull(notification.actions)
        assertEquals("Writing the ROM", notification.extras.getString("android.title"))
    }

    @Test
    fun aFileOfTheWrongSizeIsRefused() {
        choose(KEEPS)
        pick(ByteArray(1000))
        waitForText("This file cannot be a Colt ROM.")
        assertEquals(RunState.Idle, controller.state.value)
    }
}
