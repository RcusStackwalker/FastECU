package io.github.rcusstackwalker.fastecu

import android.app.Instrumentation.ActivityResult
import android.content.Intent
import android.net.Uri
import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.junit4.v2.createAndroidComposeRule
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollTo
import androidx.compose.ui.test.performTextReplacement
import androidx.test.espresso.intent.Intents
import androidx.test.espresso.intent.matcher.IntentMatchers.hasAction
import androidx.test.platform.app.InstrumentationRegistry
import io.github.rcusstackwalker.fastecu.run.RunState
import java.io.File
import org.junit.After
import org.junit.Before
import org.junit.Rule

const val READ_TIMEOUT_MS = 60_000L
const val SCREEN_TIMEOUT_MS = 10_000L

/**
 * The real app against simulated Colts, which `scripts/android-emulator-tests.sh`
 * starts and makes reachable on local ports.
 */
abstract class AppTest {
    @get:Rule
    val screen = createAndroidComposeRule<MainActivity>()

    protected val context = InstrumentationRegistry.getInstrumentation().targetContext!!
    protected val app = context.applicationContext as FastEcuApp
    protected val controller = app.controller
    protected val savedFile = File(context.cacheDir, "saved.bin")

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
            when (controller.state.value) {
                is RunState.Running, is RunState.ConfirmStart, is RunState.ConfirmErase -> false
                else -> true
            }
        }
        while (controller.state.value != RunState.Idle) controller.dismiss(controller.state.value)
    }

    protected fun shows(text: String) =
        screen.onAllNodes(hasText(text, substring = true)).fetchSemanticsNodes().isNotEmpty()

    protected fun waitForText(text: String, timeoutMs: Long = SCREEN_TIMEOUT_MS) = screen.waitUntil(timeoutMs) { shows(text) }

    protected fun press(text: String) {
        waitForText(text)
        screen.onNodeWithText(text).performScrollTo().performClick()
    }

    /** For a dialog, which does not scroll. */
    protected fun answer(question: String, button: String) {
        waitForText(question)
        screen.onNodeWithText(button).performClick()
    }

    protected fun choose(port: Int) {
        press("Debug: over TCP")
        screen.onNodeWithTag("address").performTextReplacement("127.0.0.1:$port")
    }

    protected fun startReading(port: Int) {
        choose(port)
        press("Read ROM")
        answer("Turn the ignition on", "Start reading")
    }

    protected fun waitForProgress(more: Int = 0) {
        fun done() = (controller.state.value as? RunState.Running)?.progress?.takeIf { it.index == it.count }?.done ?: 0
        val from = done()
        screen.waitUntil(SCREEN_TIMEOUT_MS) { done() > from + more }
    }

    protected fun answerPicker(action: String, resultCode: Int, uri: Uri?) =
        Intents.intending(hasAction(action)).respondWith(ActivityResult(resultCode, Intent().setData(uri)))
}
