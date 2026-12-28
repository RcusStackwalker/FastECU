package io.github.rcusstackwalker.fastecu

import android.Manifest
import android.content.Intent
import android.content.pm.PackageManager
import android.os.Build
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.activity.result.contract.ActivityResultContracts.CreateDocument
import androidx.activity.result.contract.ActivityResultContracts.RequestPermission
import androidx.compose.foundation.isSystemInDarkTheme
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.darkColorScheme
import androidx.compose.material3.lightColorScheme
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import io.github.rcusstackwalker.fastecu.run.DocumentPlace
import io.github.rcusstackwalker.fastecu.run.DocumentSource
import io.github.rcusstackwalker.fastecu.run.Job
import io.github.rcusstackwalker.fastecu.run.RunRequest
import io.github.rcusstackwalker.fastecu.run.RunService
import io.github.rcusstackwalker.fastecu.ui.RunActions
import io.github.rcusstackwalker.fastecu.ui.RunScreen
import io.github.rcusstackwalker.fastecu.ui.suggestedName
import java.time.LocalDateTime

class MainActivity : ComponentActivity() {
    private val app get() = application as FastEcuApp

    private val chooseFile =
        registerForActivityResult(CreateDocument("application/octet-stream")) { uri ->
            uri?.let { app.saver.save(DocumentPlace(contentResolver, it)) }
        }

    // Without this permission a run still works; only its notification is hidden.
    private val allowNotifications = registerForActivityResult(RequestPermission()) {}

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        enableEdgeToEdge()
        val actions =
            RunActions(
                start = ::start,
                open = { app.opener.open(DocumentSource(contentResolver, it)) },
                refuse = app.opener::refuse,
                answer = app.controller::answer,
                cancel = app.controller::cancelUnlessErased,
                stop = app.controller::cancel,
                save = ::save,
                shareLog = ::shareLog,
                close = app.controller::dismiss,
            )
        setContent {
            val state by app.controller.state.collectAsState()
            val picked by app.opener.picked.collectAsState()
            MaterialTheme(if (isSystemInDarkTheme()) darkColorScheme() else lightColorScheme()) {
                RunScreen(state, picked, app.adapters, actions)
            }
        }
    }

    private fun start(job: Job, adapter: Int) {
        app.opener.done()
        if (
            Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU &&
                checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED
        ) {
            allowNotifications.launch(Manifest.permission.POST_NOTIFICATIONS)
        }
        RunService.start(app, RunRequest(job, app.adapters[adapter]))
    }

    private fun save() {
        app.controller.rom()?.let { chooseFile.launch(suggestedName(it.size / 1024, LocalDateTime.now())) }
    }

    private fun shareLog() {
        val send =
            Intent(Intent.ACTION_SEND)
                .setType("text/plain")
                .putExtra(Intent.EXTRA_TEXT, app.controller.log.value.joinToString("\n"))
        startActivity(Intent.createChooser(send, null))
    }
}
