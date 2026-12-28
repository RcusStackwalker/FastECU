package io.github.rcusstackwalker.fastecu.run

import io.github.rcusstackwalker.fastecu.adapter.BytePipe
import io.github.rcusstackwalker.fastecu.core.CoreError
import io.github.rcusstackwalker.fastecu.core.CorePrompt
import io.github.rcusstackwalker.fastecu.core.CoreRun
import io.github.rcusstackwalker.fastecu.core.FlashCore
import io.github.rcusstackwalker.fastecu.core.Progress
import io.github.rcusstackwalker.fastecu.core.RunHost
import io.github.rcusstackwalker.fastecu.core.RunResult
import java.io.IOException
import java.util.concurrent.CompletableFuture
import java.util.concurrent.Executor
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow

/**
 * One run at a time. Runs happen on [worker]; every function may be called from
 * any thread and none of them waits for a run.
 */
class RunController(
    private val core: FlashCore,
    private val lastRead: LastRead,
    private val pendingWrite: PendingWrite,
    private val worker: Executor,
) {
    private val lock = Any()
    private val mutableState = MutableStateFlow<RunState>(RunState.Idle)
    private val mutableLog = MutableStateFlow<List<String>>(emptyList())

    // All guarded by [lock], as are changes of the state.
    private var active = false
    private var cancelRequested = false
    private var run: CoreRun? = null
    private var answer: CompletableFuture<Boolean>? = null
    private var rom: ByteArray? = null

    val state: StateFlow<RunState> = mutableState.asStateFlow()
    val log: StateFlow<List<String>> = mutableLog.asStateFlow()

    init {
        if (pendingWrite.exists()) {
            mutableState.value = RunState.NeedsWrite(pendingWrite.load(), null)
        } else {
            showLastRead()
        }
    }

    /**
     * False during a run, while a ROM waits to be saved or dismissed, and for a
     * read, or a ROM that is too small, while the ECU needs a write.
     */
    fun start(job: Job, openPipe: () -> BytePipe): Boolean =
        synchronized(lock) {
            val shown = state.value
            val unsaved = shown is RunState.ReadDone && shown.save != SaveState.SAVED
            if (active || unsaved || (shown is RunState.NeedsWrite && !shown.allows(job))) {
                return false
            }
            active = true
            cancelRequested = false
            this.rom = null
            mutableLog.value = emptyList()
            mutableState.value = RunState.Running(job, null, cancelling = false, erased = false)
            worker.execute {
                val host = Host(job)
                finish(job, host, run(job, host, openPipe))
            }
            true
        }

    /**
     * Answers [question], unless it is no longer the open one: a second tap must
     * not accept an erase that the operator has not read about.
     */
    fun answer(question: RunState, accept: Boolean) {
        synchronized(lock) { answer.takeIf { state.value === question } }?.complete(accept)
    }

    /** Declines an open question and stops the run, even after an erase: ask first. */
    fun cancel() =
        synchronized(lock) {
            if (active) {
                cancelRequested = true
                run?.cancel()
                answer?.complete(false)
                (state.value as? RunState.Running)?.let { mutableState.value = it.copy(cancelling = true) }
            }
        }

    /** For places that cannot ask first. */
    fun cancelUnlessErased() =
        synchronized(lock) {
            if ((state.value as? RunState.Running)?.erased != true) {
                cancel()
            }
        }

    /** The ROM behind [RunState.ReadDone]. */
    fun rom(): ByteArray? = synchronized(lock) { rom }

    /**
     * How saving [rom] goes. Ignored when that ROM is no longer shown, or is saved
     * already: a slow save may end long after the operator moved on.
     */
    fun setSaveState(rom: ByteArray, save: SaveState) =
        synchronized(lock) {
            val shown = state.value as? RunState.ReadDone
            if (shown != null && this.rom === rom && shown.save != SaveState.SAVED) {
                mutableState.value = shown.copy(save = save)
                if (save == SaveState.SAVED) {
                    lastRead.clear()
                }
            }
        }

    /**
     * Leaves [result], unless something else is shown by now. Discards a ROM that is not saved, and the ROM of a write that
     * the ECU needs, so ask first.
     */
    fun dismiss(result: RunState) =
        synchronized(lock) {
            if (!active && state.value === result) {
                rom = null
                when (result) {
                    is RunState.ReadDone -> lastRead.clear()
                    is RunState.NeedsWrite -> pendingWrite.clear()
                    else -> Unit
                }
                mutableState.value = RunState.Idle
                showLastRead()
            }
        }

    private fun run(job: Job, host: Host, openPipe: () -> BytePipe): RunResult {
        if (job is Job.Write) {
            try {
                pendingWrite.prepare(job.file)
            } catch (e: IOException) {
                return RunResult.Failed(CoreError.INTERNAL, notKept(e))
            }
        }
        val pipe =
            try {
                openPipe()
            } catch (e: Exception) {
                return RunResult.Failed(CoreError.DISCONNECTED, e.message ?: e.toString())
            }
        return try {
            pipe.use {
                core.openRun(it, host).use { opened ->
                    try {
                        synchronized(lock) {
                            run = opened
                            if (cancelRequested) opened.cancel()
                        }
                        when (job) {
                            is Job.Read -> opened.read(job.rom)
                            is Job.Write -> opened.write(job.file.rom, job.file.bytes)
                        }
                    } finally {
                        synchronized(lock) { run = null }
                    }
                }
            }
        } catch (e: Exception) {
            RunResult.Failed(CoreError.INTERNAL, e.toString())
        }
    }

    private fun finish(job: Job, host: Host, result: RunResult) {
        if (result is RunResult.Read) {
            try {
                lastRead.store(result.rom)
            } catch (e: IOException) {
                addLog("The ROM is only in memory until it is saved: ${e.message}")
            }
        }
        // The core reports only that the erase was declined.
        val storage = host.storageFailure
        val ended =
            if (storage != null && result == RunResult.Cancelled) {
                RunResult.Failed(CoreError.INTERNAL, notKept(storage))
            } else {
                result
            }
        if (ended is RunResult.Failed) {
            addLog("Failed (${ended.error}): ${ended.detail}")
        }
        val next = if (job is Job.Write) afterWrite(job, host, ended) else null
        synchronized(lock) {
            active = false
            when {
                next != null -> mutableState.value = next
                ended is RunResult.Read -> showRom(ended.rom)
                else -> mutableState.value = unchanged(job, ended)
            }
        }
    }

    private fun afterWrite(job: Job.Write, host: Host, result: RunResult): RunState {
        if (result == RunResult.Written) {
            pendingWrite.clear()
            return RunState.WriteDone(job.file)
        }
        pendingWrite.abandon()
        // A retry may have stopped before its own erase: the older one still counts.
        val state = unchanged(job, result)
        return when {
            host.erased -> RunState.NeedsWrite(job.file, state as? RunState.Failed)
            pendingWrite.exists() -> RunState.NeedsWrite(pendingWrite.load(), state as? RunState.Failed)
            else -> state
        }
    }

    private fun unchanged(job: Job, result: RunResult): RunState =
        if (result is RunResult.Failed) RunState.Failed(job, result.error, result.detail) else RunState.Cancelled(job)

    private fun showLastRead() {
        lastRead.load()?.let(::showRom)
    }

    private fun showRom(rom: ByteArray) {
        this.rom = rom
        mutableState.value = RunState.ReadDone(rom.size / 1024, sha256(rom), SaveState.NOT_SAVED)
    }

    private fun addLog(text: String) = synchronized(lock) { mutableLog.value = (mutableLog.value + text).takeLast(LOG_LINES) }

    private inner class Host(private val job: Job) : RunHost {
        @Volatile var erased = false // or about to be
            private set

        @Volatile var storageFailure: IOException? = null
            private set

        override fun onLog(level: Int, text: String) = addLog(text)

        // The core reports every ECU reply, over a hundred a second. Whole percents
        // are enough for the screen and the notification.
        override fun onProgress(progress: Progress) =
            synchronized(lock) {
                val shown = (state.value as? RunState.Running)?.progress
                if (shown == null || shown.index != progress.index || percent(shown) != percent(progress)) {
                    mutableState.value = running(progress)
                }
            }

        override fun onPrompt(kind: Int, arguments: Map<String, String>): Boolean =
            when {
                kind == CorePrompt.BEGIN -> ask(RunState.ConfirmStart(job))
                kind == CorePrompt.COLT_ERASE && job is Job.Write -> askToErase(job.file, arguments)
                else -> false
            }

        private fun askToErase(file: RomFile, arguments: Map<String, String>): Boolean {
            if (!ask(RunState.ConfirmErase(file, arguments["checksum_corrected"] == "yes", arguments))) {
                return false
            }
            try {
                pendingWrite.begin()
            } catch (e: IOException) {
                storageFailure = e
                return false
            }
            synchronized(lock) {
                erased = true
                mutableState.value = running(null)
            }
            return true
        }

        /** Shows [question] and waits for its answer. */
        private fun ask(question: RunState): Boolean {
            val asked = CompletableFuture<Boolean>()
            synchronized(lock) {
                if (cancelRequested) {
                    return false
                }
                answer = asked
                mutableState.value = question
            }
            val accepted = asked.get()
            synchronized(lock) {
                answer = null
                mutableState.value = running(null)
                return accepted && !cancelRequested
            }
        }

        private fun running(progress: Progress?) = RunState.Running(job, progress, cancelRequested, erased)
    }

    private companion object {
        const val LOG_LINES = 1000

        fun percent(progress: Progress) = if (progress.total <= 0) 0 else progress.done * 100L / progress.total

        fun notKept(e: IOException) = "The phone cannot keep a copy of the ROM for a retry: ${e.message}"
    }
}
