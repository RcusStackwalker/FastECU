package io.github.rcusstackwalker.fastecu.run

import io.github.rcusstackwalker.fastecu.adapter.BytePipe
import io.github.rcusstackwalker.fastecu.core.ColtRom
import io.github.rcusstackwalker.fastecu.core.CoreError
import io.github.rcusstackwalker.fastecu.core.CorePrompt
import io.github.rcusstackwalker.fastecu.core.CoreRun
import io.github.rcusstackwalker.fastecu.core.FlashCore
import io.github.rcusstackwalker.fastecu.core.Progress
import io.github.rcusstackwalker.fastecu.core.RunHost
import io.github.rcusstackwalker.fastecu.core.RunResult
import java.io.IOException
import java.security.MessageDigest
import java.util.concurrent.CompletableFuture
import java.util.concurrent.Executor
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow

/**
 * One read at a time, from start to saved file. Reads run on [worker]; every
 * function may be called from any thread and none of them waits for a read.
 */
class RunController(private val core: FlashCore, private val lastRead: LastRead, private val worker: Executor) {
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
        lastRead.load()?.let { showRom(it) }
    }

    /** False during a read, and while a ROM waits to be saved or dismissed. */
    fun start(rom: ColtRom, openPipe: () -> BytePipe): Boolean =
        synchronized(lock) {
            if (active || (state.value as? RunState.ReadDone)?.let { it.save != SaveState.SAVED } == true) {
                return false
            }
            active = true
            cancelRequested = false
            this.rom = null
            mutableLog.value = emptyList()
            mutableState.value = RunState.Running(null, false)
            worker.execute { finish(read(rom, openPipe)) }
            true
        }

    fun answerStart(accept: Boolean) {
        synchronized(lock) { answer }?.complete(accept)
    }

    /** Declines an open question and stops the read. */
    fun cancel() =
        synchronized(lock) {
            if (active) {
                cancelRequested = true
                run?.cancel()
                answer?.complete(false)
                (state.value as? RunState.Running)?.let { mutableState.value = it.copy(cancelling = true) }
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

    /** Back to the start. Discards the ROM, so ask first if it is not saved. */
    fun dismiss() =
        synchronized(lock) {
            if (!active) {
                rom = null
                lastRead.clear()
                mutableState.value = RunState.Idle
            }
        }

    private fun read(rom: ColtRom, openPipe: () -> BytePipe): RunResult {
        val pipe =
            try {
                openPipe()
            } catch (e: Exception) {
                return RunResult.Failed(CoreError.DISCONNECTED, e.message ?: e.toString())
            }
        return try {
            pipe.use {
                core.openRun(it, Host(rom)).use { opened ->
                    try {
                        synchronized(lock) {
                            run = opened
                            if (cancelRequested) opened.cancel()
                        }
                        opened.read(rom)
                    } finally {
                        synchronized(lock) { run = null }
                    }
                }
            }
        } catch (e: Exception) {
            RunResult.Failed(CoreError.INTERNAL, e.toString())
        }
    }

    private fun finish(result: RunResult) {
        if (result is RunResult.Read) {
            try {
                lastRead.store(result.rom)
            } catch (e: IOException) {
                addLog("The ROM is only in memory until it is saved: ${e.message}")
            }
        }
        if (result is RunResult.Failed) {
            addLog("Failed (${result.error}): ${result.detail}")
        }
        synchronized(lock) {
            active = false
            when (result) {
                is RunResult.Read -> showRom(result.rom)
                is RunResult.Failed -> mutableState.value = RunState.Failed(result.error, result.detail)
                RunResult.Written -> error("a read cannot write")
                RunResult.Cancelled -> mutableState.value = RunState.Cancelled
            }
        }
    }

    private fun showRom(rom: ByteArray) {
        this.rom = rom
        mutableState.value = RunState.ReadDone(rom.size / 1024, sha256(rom), SaveState.NOT_SAVED)
    }

    private fun addLog(text: String) = synchronized(lock) { mutableLog.value = (mutableLog.value + text).takeLast(LOG_LINES) }

    private inner class Host(private val rom: ColtRom) : RunHost {
        override fun onLog(level: Int, text: String) = addLog(text)

        // The core reports every ECU reply, over a hundred a second. Whole percents
        // are enough for the screen and the notification.
        override fun onProgress(progress: Progress) =
            synchronized(lock) {
                val shown = (state.value as? RunState.Running)?.progress
                if (shown == null || shown.index != progress.index || percent(shown) != percent(progress)) {
                    mutableState.value = RunState.Running(progress, cancelRequested)
                }
            }

        // This app only reads, so it knows no other question.
        override fun onPrompt(kind: Int, arguments: Map<String, String>): Boolean {
            if (kind != CorePrompt.BEGIN) {
                return false
            }
            val asked = CompletableFuture<Boolean>()
            synchronized(lock) {
                if (cancelRequested) {
                    return false
                }
                answer = asked
                mutableState.value = RunState.ConfirmStart(rom)
            }
            val accepted = asked.get()
            synchronized(lock) {
                answer = null
                mutableState.value = RunState.Running(null, cancelRequested)
            }
            return accepted
        }
    }

    private companion object {
        const val LOG_LINES = 1000

        fun percent(progress: Progress) = if (progress.total <= 0) 0 else progress.done * 100L / progress.total

        fun sha256(data: ByteArray): String =
            MessageDigest.getInstance("SHA-256").digest(data).joinToString("") { "%02x".format(it) }
    }
}
