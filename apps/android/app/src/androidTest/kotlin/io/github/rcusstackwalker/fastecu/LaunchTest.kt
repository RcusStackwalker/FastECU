package io.github.rcusstackwalker.fastecu

import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.junit4.v2.createAndroidComposeRule
import androidx.compose.ui.test.onNodeWithText
import org.junit.Rule
import org.junit.Test

class LaunchTest {
    @get:Rule
    val app = createAndroidComposeRule<MainActivity>()

    @Test
    fun showsTheCoreVersion() {
        app.onNodeWithText("Core interface 1").assertIsDisplayed()
    }
}
