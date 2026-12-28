package io.github.rcusstackwalker.fastecu.ui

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
import io.github.rcusstackwalker.fastecu.core.ColtRom
import io.github.rcusstackwalker.fastecu.run.RunState

/** What the screen can ask for. */
class ReadActions(
    val read: (ColtRom, adapter: Int) -> Unit,
    val answerStart: (Boolean) -> Unit,
    val cancel: () -> Unit,
    val save: () -> Unit,
    val shareLog: () -> Unit,
    val close: () -> Unit,
)

@Composable
fun ReadScreen(state: RunState, saveFailed: Boolean, adapters: List<AdapterSource>, actions: ReadActions) {
    Scaffold { insets ->
        Column(
            Modifier.padding(insets).padding(16.dp).fillMaxWidth().verticalScroll(rememberScrollState()),
            verticalArrangement = Arrangement.spacedBy(16.dp),
        ) {
            Text(stringResource(R.string.title), style = MaterialTheme.typography.headlineSmall)
            when (state) {
                RunState.Idle -> Setup(adapters, actions.read)
                is RunState.ConfirmStart -> ConfirmStart(actions.answerStart)
                is RunState.Running -> Running(state, actions.cancel)
                is RunState.ReadDone -> ReadDone(state, saveFailed, actions)
                RunState.Cancelled -> Ended(stringResource(R.string.read_cancelled), null, actions)
                is RunState.Failed -> Ended(stringResource(failureText(state.error)), state.detail, actions)
            }
        }
    }
}

@Composable
private fun Setup(adapters: List<AdapterSource>, read: (ColtRom, Int) -> Unit) {
    var adapter by rememberSaveable { mutableIntStateOf(0) }
    var rom by rememberSaveable { mutableStateOf(ColtRom.KIB_512) }

    Text(stringResource(R.string.adapter), style = MaterialTheme.typography.titleMedium)
    if (adapters.isEmpty()) {
        Text(stringResource(R.string.no_adapter))
        return
    }
    adapters.forEachIndexed { index, source ->
        val ready by source.ready.collectAsState()
        Choice(index == adapter, { adapter = index }) {
            Column {
                Text(source.label)
                Text(
                    stringResource(if (ready) R.string.adapter_ready else R.string.adapter_missing),
                    style = MaterialTheme.typography.bodySmall,
                )
            }
        }
    }
    val chosen = adapters[adapter]
    val ready by chosen.ready.collectAsState()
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
    if (!ready) {
        OutlinedButton(chosen::requestAccess) { Text(stringResource(R.string.allow_access)) }
    }

    Text(stringResource(R.string.rom_size), style = MaterialTheme.typography.titleMedium)
    ColtRom.entries.forEach {
        Choice(it == rom, { rom = it }) { Text(stringResource(R.string.kib, it.sizeKib)) }
    }
    Button({ read(rom, adapter) }, enabled = ready) { Text(stringResource(R.string.read_rom)) }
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
private fun ConfirmStart(answer: (Boolean) -> Unit) {
    AlertDialog(
        onDismissRequest = { answer(false) },
        confirmButton = { Button({ answer(true) }) { Text(stringResource(R.string.start_reading)) } },
        dismissButton = { TextButton({ answer(false) }) { Text(stringResource(R.string.cancel)) } },
        title = { Text(stringResource(R.string.confirm_title)) },
        text = { Text(stringResource(R.string.confirm_start)) },
    )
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
    OutlinedButton(cancel, enabled = !state.cancelling) {
        Text(stringResource(if (state.cancelling) R.string.cancelling else R.string.cancel))
    }
}

@Composable
private fun ReadDone(state: RunState.ReadDone, saveFailed: Boolean, actions: ReadActions) {
    var askDiscard by rememberSaveable { mutableStateOf(false) }

    Text(stringResource(R.string.read_done, state.sizeKib), style = MaterialTheme.typography.titleMedium)
    SelectionContainer { Text(stringResource(R.string.sha256, state.sha256)) }
    if (state.saved) {
        Text(stringResource(R.string.saved))
    } else {
        if (saveFailed) {
            Text(stringResource(R.string.save_failed), color = MaterialTheme.colorScheme.error)
        }
        Button(actions.save) { Text(stringResource(R.string.save_rom)) }
    }
    OutlinedButton(actions.shareLog) { Text(stringResource(R.string.share_log)) }
    OutlinedButton({ if (state.saved) actions.close() else askDiscard = true }) { Text(stringResource(R.string.close)) }

    if (askDiscard) {
        AlertDialog(
            onDismissRequest = { askDiscard = false },
            confirmButton = {
                Button({
                    askDiscard = false
                    actions.close()
                }) {
                    Text(stringResource(R.string.discard))
                }
            },
            dismissButton = { TextButton({ askDiscard = false }) { Text(stringResource(R.string.keep)) } },
            text = { Text(stringResource(R.string.discard_question)) },
        )
    }
}

@Composable
private fun Ended(text: String, detail: String?, actions: ReadActions) {
    Text(text)
    if (!detail.isNullOrEmpty()) {
        Text(detail, style = MaterialTheme.typography.bodySmall)
    }
    OutlinedButton(actions.shareLog) { Text(stringResource(R.string.share_log)) }
    OutlinedButton(actions.close) { Text(stringResource(R.string.close)) }
}
