package io.github.rcusstackwalker.fastecu

import android.app.Activity
import android.app.Instrumentation.ActivityResult
import android.app.NotificationManager
import android.content.Intent
import android.net.Uri
import androidx.compose.ui.test.assertIsNotEnabled
import androidx.compose.ui.test.assertIsSelected
import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.junit4.v2.createAndroidComposeRule
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollTo
import androidx.compose.ui.test.performTextReplacement
import androidx.lifecycle.Lifecycle
import androidx.test.espresso.intent.Intents
import androidx.test.espresso.intent.matcher.IntentMatchers.hasAction
import androidx.test.platform.app.InstrumentationRegistry
import io.github.rcusstackwalker.fastecu.run.RunState
import java.io.File
import org.junit.After
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Rule
import org.junit.Test

/**
 * The real app against simulated Colts, which `scripts/android-emulator-tests.sh`
 * starts and makes reachable on these local ports.
 */
class ReadFlowTest {
    private companion object {
        const val NORMAL = 29100
        const val SLOW = 29101
        const val DISCONNECTS = 29102

        const val READ_TIMEOUT_MS = 60_000L
        const val SCREEN_TIMEOUT_MS = 10_000L
    }

    @get:Rule
    val screen = createAndroidComposeRule<MainActivity>()

    private val context = InstrumentationRegistry.getInstrumentation().targetContext
    private val controller = (context.applicationContext as FastEcuApp).controller
    private val savedFile = File(context.cacheDir, "saved.bin")

    @Before
    fun reset() {
        endRun()
        savedFile.delete()
        Intents.init()
    }

    @After
    fun release() {
        Intents.release()
        endRun()
    }

    private fun endRun() {
        controller.cancel()
        screen.waitUntil(SCREEN_TIMEOUT_MS) {
            controller.state.value !is RunState.Running && controller.state.value !is RunState.ConfirmStart
        }
        controller.dismiss()
    }

    private fun waitForText(text: String, timeoutMs: Long = SCREEN_TIMEOUT_MS) =
        screen.waitUntil(timeoutMs) { screen.onAllNodes(hasText(text, substring = true)).fetchSemanticsNodes().isNotEmpty() }

    private fun press(text: String) {
        waitForText(text)
        screen.onNodeWithText(text).performScrollTo().performClick()
    }

    private fun startReading(port: Int) {
        press("Debug: over TCP")
        screen.onNodeWithTag("address").performTextReplacement("127.0.0.1:$port")
        press("Read ROM")
        waitForText("Turn the ignition on")
        screen.onNodeWithText("Start reading").performClick()
    }

    private fun waitForProgress(more: Int = 0) {
        fun done() = (controller.state.value as? RunState.Running)?.progress?.takeIf { it.index == it.count }?.done ?: 0
        val from = done()
        screen.waitUntil(SCREEN_TIMEOUT_MS) { done() > from + more }
    }

    private fun answerPicker(resultCode: Int, uri: Uri?) =
        Intents.intending(hasAction(Intent.ACTION_CREATE_DOCUMENT))
            .respondWith(ActivityResult(resultCode, Intent().setData(uri)))

    @Test
    fun withoutAnOpenPortReadingIsNotOffered() {
        press("OpenPort 2.0")
        waitForText("Not connected")
        screen.onNodeWithText("Read ROM").assertIsNotEnabled()
    }

    @Test
    fun savesTheRomThatWasRead() {
        answerPicker(Activity.RESULT_OK, Uri.fromFile(savedFile))
        startReading(NORMAL)
        waitForText("Read 512 KiB", READ_TIMEOUT_MS)
        press("Save ROM")
        waitForText("Saved")

        // The simulator's pattern; see apps/wire_server/simulated_pipe.h.
        val expected = ByteArray(512 * 1024) { (it * 31 + (it shr 8)).toByte() }
        assertArrayEquals(expected, savedFile.readBytes())
    }

    @Test
    fun aRomIsKeptUntilItIsSavedOrDiscarded() {
        startReading(NORMAL)
        waitForText("Read 512 KiB", READ_TIMEOUT_MS)

        answerPicker(Activity.RESULT_CANCELED, null) // the picker is dismissed
        press("Save ROM")
        waitForText("Read 512 KiB")
        assertEquals(512 * 1024, controller.rom()?.size)

        answerPicker(Activity.RESULT_OK, Uri.fromFile(File(context.cacheDir, "missing/folder/rom.bin")))
        press("Save ROM")
        waitForText("could not be saved")
        assertEquals(512 * 1024, controller.rom()?.size)

        press("Close")
        waitForText("has not been saved")
        screen.onNodeWithText("Keep").performClick()
        assertTrue(controller.state.value is RunState.ReadDone)

        press("Close")
        screen.onNodeWithText("Discard").performClick()
        screen.waitUntil(SCREEN_TIMEOUT_MS) { controller.state.value == RunState.Idle }
    }

    @Test
    fun cancelStopsTheRead() {
        startReading(SLOW)
        waitForProgress()
        press("Cancel")
        waitForText("cancelled")
        assertTrue(controller.state.value is RunState.Cancelled)
    }

    @Test
    fun aLostConnectionSaysTheEcuWasNotChanged() {
        startReading(DISCONNECTS)
        waitForText("The adapter was disconnected. The ECU was not changed.")
    }

    @Test
    fun theNextReadStartsWithTheSameChoices() {
        press("384 KiB")
        startReading(DISCONNECTS)
        press("Close")
        waitForText("ROM size")
        screen.onNodeWithText("Debug: over TCP").assertIsSelected()
        screen.onNodeWithText("384 KiB").assertIsSelected()
    }

    @Test
    fun recreatingTheScreenKeepsTheRun() {
        startReading(SLOW)
        waitForProgress()
        screen.activityRule.scenario.recreate()
        waitForProgress(more = 1)
        press("Cancel")
        waitForText("cancelled")
    }

    @Test
    fun leavingTheAppKeepsTheRun() {
        startReading(SLOW)
        waitForProgress()
        screen.activityRule.scenario.moveToState(Lifecycle.State.CREATED)

        val before = (controller.state.value as RunState.Running).progress!!.done
        Thread.sleep(2000)
        assertTrue((controller.state.value as RunState.Running).progress!!.done > before)
        val notifications = context.getSystemService(NotificationManager::class.java).activeNotifications
        assertEquals(1, notifications.size)

        // Cancel from the notification, as the operator would.
        notifications.single().notification.actions.single().actionIntent.send()
        screen.activityRule.scenario.moveToState(Lifecycle.State.RESUMED)
        waitForText("cancelled")
        screen.waitUntil(SCREEN_TIMEOUT_MS) {
            context.getSystemService(NotificationManager::class.java).activeNotifications.isEmpty()
        }
    }
}
