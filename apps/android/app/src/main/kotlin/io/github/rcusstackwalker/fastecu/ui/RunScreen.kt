package io.github.rcusstackwalker.fastecu.ui

import android.net.Uri
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts.OpenDocument
import androidx.annotation.StringRes
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.selection.selectable
import androidx.compose.foundation.text.selection.SelectionContainer
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Button
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.RadioButton
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.MutableIntState
import androidx.compose.runtime.MutableState
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.unit.dp
import io.github.rcusstackwalker.fastecu.R
import io.github.rcusstackwalker.fastecu.adapter.AdapterSource
import io.github.rcusstackwalker.fastecu.adapter.AdapterState
import io.github.rcusstackwalker.fastecu.core.ColtRom
import io.github.rcusstackwalker.fastecu.run.Job
import io.github.rcusstackwalker.fastecu.run.PickedFile
import io.github.rcusstackwalker.fastecu.run.RomFile
import io.github.rcusstackwalker.fastecu.run.RunState
import io.github.rcusstackwalker.fastecu.run.SaveState

/** What the screen can ask for. An adapter is an index into the list the screen gets. */
class RunActions(
    val start: (Job, adapter: Int) -> Unit,
    val open: (Uri) -> Unit,
    val answer: (Boolean) -> Unit,
    val cancel: () -> Unit,
    val save: () -> Unit,
    val shareLog: () -> Unit,
    val close: () -> Unit,
)

@Composable
fun RunScreen(state: RunState, picked: PickedFile, adapters: List<AdapterSource>, actions: RunActions) {
    // Kept here, so that the next run starts with the same choices.
    val adapter = rememberSaveable { mutableIntStateOf(0) }
    val rom = rememberSaveable { mutableStateOf(ColtRom.KIB_512) }
    val pickFile = rememberLauncherForActivityResult(OpenDocument()) { uri -> uri?.let(actions.open) }

    // Android lets the app start its service only while it is on screen, which is
    // when this runs.
    LaunchedEffect(picked) {
        if (picked is PickedFile.Ready) {
            actions.start(Job.Write(picked.file), adapter.intValue)
        }
    }

    Scaffold { insets ->
        Column(
            Modifier.padding(insets).padding(16.dp).fillMaxWidth().verticalScroll(rememberScrollState()),
            verticalArrangement = Arrangement.spacedBy(16.dp),
        ) {
            Text(stringResource(R.string.title), style = MaterialTheme.typography.headlineSmall)
            when (state) {
                RunState.Idle -> {
                    val ready = chooseAdapter(adapters, adapter)
                    ChooseRom(rom)
                    Button({ actions.start(Job.Read(rom.value), adapter.intValue) }, enabled = ready) {
                        Text(stringResource(R.string.read_rom))
                    }
                    PickRom(R.string.write_rom, picked, ready) { pickFile.launch(ANY_FILE) }
                }
                is RunState.ConfirmStart -> ConfirmStart(state.job, actions.answer)
                is RunState.ConfirmErase -> ConfirmErase(state, actions.answer)
                is RunState.Running -> Running(state, actions.cancel)
                is RunState.ReadDone -> ReadDone(state, actions)
                is RunState.WriteDone -> Ended(stringResource(R.string.write_done), null, actions)
                is RunState.Cancelled -> {
                    val text = if (state.job is Job.Write) R.string.write_cancelled else R.string.read_cancelled
                    Ended(stringResource(text), null, actions)
                }
                is RunState.Failed -> Ended(stringResource(failureText(state)), state.detail, actions)
                is RunState.NeedsWrite -> {
                    NeedsWrite(state)
                    val ready = chooseAdapter(adapters, adapter)
                    Button({ actions.start(Job.Write(state.file), adapter.intValue) }, enabled = ready) {
                        Text(stringResource(R.string.write_again))
                    }
                    PickRom(R.string.write_another, picked, ready) { pickFile.launch(ANY_FILE) }
                    OutlinedButton(actions.shareLog) { Text(stringResource(R.string.share_log)) }
                    AskThen(R.string.close, R.string.close_question, R.string.go_back, R.string.close_anyway, actions.close)
                }
            }
        }
    }
}

private val ANY_FILE = arrayOf("*/*")

/** True when the chosen adapter can be used. */
@Composable
private fun chooseAdapter(adapters: List<AdapterSource>, chosenAdapter: MutableIntState): Boolean {
    var adapter by chosenAdapter

    Text(stringResource(R.string.adapter), style = MaterialTheme.typography.titleMedium)
    adapters.forEachIndexed { index, source ->
        val state by source.state.collectAsState()
        Choice(index == adapter, { adapter = index }) {
            Column {
                Text(source.label)
                Text(stringResource(adapterText(state)), style = MaterialTheme.typography.bodySmall)
            }
        }
    }
    val chosen = adapters[adapter]
    val state by chosen.state.collectAsState()
    chosen.address?.let { address ->
        val text by address.collectAsState()
        OutlinedTextField(
            text,
            { address.value = it },
            Modifier.testTag("address"),
            label = { Text(stringResource(R.string.address)) },
            singleLine = true,
        )
    }
    if (state == AdapterState.NEEDS_ACCESS) {
        OutlinedButton(chosen::requestAccess) { Text(stringResource(R.string.allow_access)) }
    }
    return state == AdapterState.READY
}

@Composable
private fun ChooseRom(chosenRom: MutableState<ColtRom>) {
    var rom by chosenRom

    Text(stringResource(R.string.rom_size), style = MaterialTheme.typography.titleMedium)
    ColtRom.entries.forEach {
        Choice(it == rom, { rom = it }) { Text(stringResource(R.string.kib, it.sizeKib)) }
    }
}

@Composable
private fun PickRom(@StringRes label: Int, picked: PickedFile, ready: Boolean, pick: () -> Unit) {
    OutlinedButton(pick, enabled = ready && picked != PickedFile.Opening) { Text(stringResource(label)) }
    when (picked) {
        PickedFile.None, is PickedFile.Ready -> Unit
        PickedFile.Opening -> Text(stringResource(R.string.opening_file))
        PickedFile.WrongSize -> Text(stringResource(R.string.wrong_size), color = MaterialTheme.colorScheme.error)
        PickedFile.Unreadable -> Text(stringResource(R.string.unreadable), color = MaterialTheme.colorScheme.error)
    }
}

@Composable
private fun Choice(selected: Boolean, choose: () -> Unit, content: @Composable () -> Unit) {
    Row(
        Modifier.fillMaxWidth().selectable(selected, role = Role.RadioButton, onClick = choose).padding(8.dp),
        horizontalArrangement = Arrangement.spacedBy(12.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        RadioButton(selected, onClick = null)
        content()
    }
}

@Composable
private fun ConfirmStart(job: Job, answer: (Boolean) -> Unit) {
    val writes = job is Job.Write
    AlertDialog(
        onDismissRequest = { answer(false) },
        confirmButton = {
            Button({ answer(true) }) {
                Text(stringResource(if (writes) R.string.continue_button else R.string.start_reading))
            }
        },
        dismissButton = { TextButton({ answer(false) }) { Text(stringResource(R.string.cancel)) } },
        title = { Text(stringResource(if (writes) R.string.confirm_write_title else R.string.confirm_title)) },
        text = { Text(stringResource(if (writes) R.string.confirm_write else R.string.confirm_start)) },
    )
}

@Composable
private fun ConfirmErase(question: RunState.ConfirmErase, answer: (Boolean) -> Unit) {
    val arguments = question.arguments
    AlertDialog(
        onDismissRequest = {}, // only the buttons answer this
        confirmButton = { Button({ answer(true) }) { Text(stringResource(R.string.erase_and_write)) } },
        dismissButton = { TextButton({ answer(false) }) { Text(stringResource(R.string.cancel)) } },
        title = { Text(stringResource(R.string.erase_title)) },
        text = {
            Column(Modifier.verticalScroll(rememberScrollState()), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                FileDetails(question.file)
                Text(
                    stringResource(
                        R.string.erase_range,
                        arguments["writable_start_hex"].orEmpty(),
                        arguments["rom_end_hex"].orEmpty(),
                    ),
                )
                if (question.checksumCorrected) {
                    Text(stringResource(R.string.checksum_corrected), color = MaterialTheme.colorScheme.error)
                }
                Text(stringResource(R.string.erase_warning))
            }
        },
    )
}

@Composable
private fun FileDetails(file: RomFile) {
    Text(stringResource(R.string.file_details, file.name, file.rom.sizeKib), style = MaterialTheme.typography.titleSmall)
    Text(stringResource(R.string.sha256, file.sha256), style = MaterialTheme.typography.bodySmall)
}

@Composable
private fun Running(state: RunState.Running, cancel: () -> Unit) {
    val progress = state.progress
    if (progress == null) {
        Text(stringResource(R.string.connecting))
        LinearProgressIndicator(Modifier.fillMaxWidth())
    } else {
        Text(stringResource(R.string.step, progress.index, progress.count, progress.phase))
        LinearProgressIndicator({ fraction(progress.done, progress.total) }, Modifier.fillMaxWidth())
    }
    if (state.cancelling) {
        OutlinedButton({}, enabled = false) { Text(stringResource(R.string.cancelling)) }
    } else if (state.erased) {
        AskThen(R.string.cancel, R.string.stop_question, R.string.keep_writing, R.string.stop, cancel)
    } else {
        OutlinedButton(cancel) { Text(stringResource(R.string.cancel)) }
    }
}

@Composable
private fun NeedsWrite(state: RunState.NeedsWrite) {
    Text(stringResource(R.string.needs_write), color = MaterialTheme.colorScheme.error)
    state.reason?.let { Text(it.detail, style = MaterialTheme.typography.bodySmall) }
    FileDetails(state.file)
}

/** A button that asks [question] before it acts. */
@Composable
private fun AskThen(
    @StringRes label: Int,
    @StringRes question: Int,
    @StringRes keep: Int,
    @StringRes confirm: Int,
    act: () -> Unit,
) {
    var asking by rememberSaveable { mutableStateOf(false) }

    OutlinedButton({ asking = true }) { Text(stringResource(label)) }
    if (asking) {
        AlertDialog(
            onDismissRequest = { asking = false },
            confirmButton = {
                Button({
                    asking = false
                    act()
                }) {
                    Text(stringResource(confirm))
                }
            },
            dismissButton = { TextButton({ asking = false }) { Text(stringResource(keep)) } },
            text = { Text(stringResource(question)) },
        )
    }
}

@Composable
private fun ReadDone(state: RunState.ReadDone, actions: RunActions) {
    Text(stringResource(R.string.read_done, state.sizeKib), style = MaterialTheme.typography.titleMedium)
    SelectionContainer { Text(stringResource(R.string.sha256, state.sha256)) }
    when (state.save) {
        SaveState.NOT_SAVED -> Unit
        SaveState.SAVING -> Text(stringResource(R.string.saving))
        SaveState.FAILED -> Text(stringResource(R.string.save_failed), color = MaterialTheme.colorScheme.error)
        SaveState.SAVED -> Text(stringResource(R.string.saved))
    }
    // Also offered while saving, because a slow place may never finish.
    if (state.save != SaveState.SAVED) {
        Button(actions.save) { Text(stringResource(R.string.save_rom)) }
    }
    OutlinedButton(actions.shareLog) { Text(stringResource(R.string.share_log)) }
    if (state.save == SaveState.SAVED) {
        OutlinedButton(actions.close) { Text(stringResource(R.string.close)) }
    } else {
        AskThen(R.string.close, R.string.discard_question, R.string.keep, R.string.discard, actions.close)
    }
}

@Composable
private fun Ended(text: String, detail: String?, actions: RunActions) {
    Text(text)
    if (!detail.isNullOrEmpty()) {
        Text(detail, style = MaterialTheme.typography.bodySmall)
    }
    OutlinedButton(actions.shareLog) { Text(stringResource(R.string.share_log)) }
    OutlinedButton(actions.close) { Text(stringResource(R.string.close)) }
}
