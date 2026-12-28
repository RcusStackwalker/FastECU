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
import java.util.concurrent.CountDownLatch
import java.util.concurrent.Executors
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicInteger
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeout
import org.junit.After
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import org.junit.rules.Timeout

/** Behaves like the real core: asks to begin, then does what the test says. */
private class FakeCore : FlashCore {
    @Volatile var cancelled = CountDownLatch(1)
    var openFailure: RuntimeException? = null
    var body: (RunHost) -> RunResult = { RunResult.Read(ROM) }

    override fun openRun(pipe: BytePipe, host: RunHost): CoreRun {
        openFailure?.let { throw it }
        cancelled = CountDownLatch(1)
        return object : CoreRun {
            override fun read(rom: ColtRom): RunResult =
                if (isCancelled() || !host.onPrompt(CorePrompt.BEGIN, emptyMap())) {
                    RunResult.Cancelled
                } else {
                    body(host)
                }

            override fun write(rom: ColtRom, file: ByteArray) = RunResult.Written

            override fun cancel() = cancelled.countDown()

            override fun close() = Unit
        }
    }

    fun isCancelled() = cancelled.count == 0L

    fun waitForCancel(): RunResult {
        assertTrue(cancelled.await(5, TimeUnit.SECONDS))
        return RunResult.Cancelled
    }

    companion object {
        val ROM = ByteArray(384 * 1024) { (it % 251).toByte() }
    }
}

class RunControllerTest {
    @get:Rule
    val limit: Timeout = Timeout.seconds(10)

    @get:Rule
    val folder = TemporaryFolder()

    private val worker = Executors.newSingleThreadExecutor()
    private val core = FakeCore()
    private val lastRead by lazy { LastRead(folder.root) }
    private val controller by lazy { RunController(core, lastRead, worker) }
    private val opened = AtomicInteger()
    private val closed = AtomicInteger()

    @After
    fun stop() {
        worker.shutdownNow()
    }

    private fun openPipe(): BytePipe {
        opened.incrementAndGet()
        return object : BytePipe {
            override fun read(buffer: ByteArray, timeoutMs: Int) = 0

            override fun write(data: ByteArray, timeoutMs: Int) = true

            override fun close() {
                closed.incrementAndGet()
            }
        }
    }

    private fun start() = controller.start(ColtRom.KIB_384, ::openPipe)

    private inline fun <reified T : RunState> await(noinline matches: (T) -> Boolean = { true }): T =
        runBlocking {
            withTimeout(5000) { controller.state.first { it is T && matches(it) } as T }
        }

    private fun startAndAccept() {
        assertTrue(start())
        await<RunState.ConfirmStart>()
        controller.answerStart(true)
    }

    @Test
    fun aReadGoesFromConfirmToDone() {
        val progress = Progress("Read ROM", 3, 3, 5, 10)
        val resume = CountDownLatch(1)
        core.body = {
            it.onProgress(progress)
            resume.await()
            RunResult.Read(FakeCore.ROM)
        }
        assertEquals(RunState.Idle, controller.state.value)

        assertTrue(start())
        assertEquals(ColtRom.KIB_384, await<RunState.ConfirmStart>().rom)
        controller.answerStart(true)
        assertEquals(RunState.Running(progress, false), await<RunState.Running> { it.progress != null })
        resume.countDown()

        val sha = "c403526fc3d40eeedcad1239be986bf6be65fb10413f08898bbebe5f1a45c8b3"
        assertEquals(RunState.ReadDone(384, sha, SaveState.NOT_SAVED), await<RunState.ReadDone>())
        assertArrayEquals(FakeCore.ROM, controller.rom())
    }

    @Test
    fun progressIsPublishedOncePerPercentAndPhase() {
        val published = mutableListOf<Progress?>()
        core.body = { host ->
            for (phase in 1..2) {
                for (done in 0..2000) {
                    host.onProgress(Progress("phase $phase", phase, 2, done, 2000))
                    val shown = (controller.state.value as RunState.Running).progress
                    if (published.lastOrNull() != shown) published += shown
                }
            }
            RunResult.Cancelled
        }
        startAndAccept()
        await<RunState.Cancelled>()

        assertEquals(202, published.size)
        assertEquals(Progress("phase 1", 1, 2, 0, 2000), published.first())
        assertEquals(Progress("phase 2", 2, 2, 2000, 2000), published.last())
    }

    @Test
    fun decliningEndsTheRun() {
        start()
        await<RunState.ConfirmStart>()
        controller.answerStart(false)
        await<RunState.Cancelled>()
        controller.dismiss()
        assertEquals(RunState.Idle, controller.state.value)
    }

    @Test
    fun cancelAnswersAnOpenPrompt() {
        start()
        await<RunState.ConfirmStart>()
        controller.cancel()
        await<RunState.Cancelled>()
    }

    @Test
    fun cancelShowsCancellingUntilTheCoreReturns() {
        val finish = CountDownLatch(1)
        core.body = {
            core.waitForCancel()
            it.onProgress(Progress("Read ROM", 1, 1, 1, 2))
            finish.await()
            RunResult.Cancelled
        }
        startAndAccept()
        await<RunState.Running>()
        controller.cancel()

        assertTrue(await<RunState.Running> { it.progress != null }.cancelling)
        finish.countDown()
        await<RunState.Cancelled>()
    }

    @Test
    fun cancelWhileTheAdapterOpensStopsTheRun() {
        val opening = CountDownLatch(1)
        val resume = CountDownLatch(1)
        controller.start(ColtRom.KIB_384) {
            opening.countDown()
            resume.await()
            openPipe()
        }
        opening.await()
        controller.cancel()
        resume.countDown()
        await<RunState.Cancelled>()
    }

    @Test
    fun aCancelDoesNotReachTheNextRun() {
        start()
        await<RunState.ConfirmStart>()
        controller.cancel()
        await<RunState.Cancelled>()
        controller.cancel()

        startAndAccept()
        await<RunState.ReadDone>()
    }

    @Test
    fun otherPromptsAreDeclinedWithoutAsking() {
        val answers = mutableListOf<Boolean>()
        core.body = {
            answers += it.onPrompt(CorePrompt.COLT_ERASE, mapOf("capacity_kib" to "384"))
            answers += it.onPrompt(99, emptyMap())
            RunResult.Cancelled
        }
        startAndAccept()
        await<RunState.Cancelled>()
        assertEquals(listOf(false, false), answers)
    }

    @Test
    fun aSecondStartIsRefused() {
        start()
        await<RunState.ConfirmStart>()
        assertFalse(start())
        controller.dismiss()
        assertTrue(controller.state.value is RunState.ConfirmStart)
        controller.answerStart(false)
        await<RunState.Cancelled>()
        assertEquals(1, opened.get())
    }

    @Test
    fun aFailureIsShownAndLogged() {
        core.body = { RunResult.Failed(CoreError.DISCONNECTED, "unplugged") }
        startAndAccept()
        assertEquals(RunState.Failed(CoreError.DISCONNECTED, "unplugged"), await<RunState.Failed>())
        assertTrue(controller.log.value.last().contains("unplugged"))
    }

    @Test
    fun anAdapterThatDoesNotOpenIsDisconnected() {
        controller.start(ColtRom.KIB_384) { throw IOException("no adapter") }
        assertEquals(RunState.Failed(CoreError.DISCONNECTED, "no adapter"), await<RunState.Failed>())
    }

    @Test
    fun anExceptionBecomesAFailure() {
        core.body = { throw IllegalStateException("broken") }
        startAndAccept()
        assertEquals(CoreError.INTERNAL, await<RunState.Failed>().error)
    }

    @Test
    fun thePipeIsClosedAfterEveryOutcome() {
        val outcomes =
            listOf<(RunHost) -> RunResult>(
                { RunResult.Failed(CoreError.TIMEOUT, "") },
                { throw IllegalStateException() },
                { RunResult.Cancelled },
                { RunResult.Read(FakeCore.ROM) },
            )
        for ((index, outcome) in outcomes.withIndex()) {
            core.body = outcome
            startAndAccept()
            await<RunState> { it !is RunState.Running && it !is RunState.ConfirmStart }
            assertEquals(index + 1, closed.get())
            assertEquals(index + 1, opened.get())
        }
    }

    @Test
    fun thePipeIsClosedWhenTheCoreRefusesTheRun() {
        core.openFailure = IllegalStateException("version")
        start()
        await<RunState.Failed>()
        assertEquals(1, closed.get())
    }

    @Test
    fun anUnsavedReadIsRestored() {
        startAndAccept()
        val done = await<RunState.ReadDone>()

        val next = RunController(core, lastRead, worker)
        assertEquals(done, next.state.value)
        assertArrayEquals(FakeCore.ROM, next.rom())
    }

    @Test
    fun aSavedReadIsNotRestored() {
        startAndAccept()
        await<RunState.ReadDone>()
        controller.setSaveState(controller.rom()!!, SaveState.SAVED)
        assertEquals(SaveState.SAVED, (controller.state.value as RunState.ReadDone).save)
        assertEquals(RunState.Idle, RunController(core, lastRead, worker).state.value)
    }

    @Test
    fun anUnsavedReadIsNotReplacedByStarting() {
        startAndAccept()
        await<RunState.ReadDone>()
        assertFalse(start())

        controller.dismiss()
        assertEquals(RunState.Idle, controller.state.value)
        assertNull(controller.rom())
        assertNull(lastRead.load())
        assertTrue(start())
        await<RunState.ConfirmStart>()
        controller.cancel()
    }

    @Test
    fun aReadThatCannotBeStoredCanStillBeSaved() {
        val controller = RunController(core, LastRead(folder.root.resolve("missing/folder")), worker)
        folder.newFile("missing") // a file where the folder should be
        controller.start(ColtRom.KIB_384, ::openPipe)
        runBlocking { withTimeout(5000) { controller.state.first { it is RunState.ConfirmStart } } }
        controller.answerStart(true)
        runBlocking { withTimeout(5000) { controller.state.first { it is RunState.ReadDone } } }
        assertArrayEquals(FakeCore.ROM, controller.rom())
    }

    @Test
    fun theLogKeepsTheLastThousandLines() {
        core.body = { host ->
            repeat(1500) { host.onLog(3, "line $it") }
            RunResult.Read(FakeCore.ROM)
        }
        startAndAccept()
        await<RunState.ReadDone>()
        assertEquals(1000, controller.log.value.size)
        assertTrue(controller.log.value.last().endsWith("line 1499"))
    }
}
