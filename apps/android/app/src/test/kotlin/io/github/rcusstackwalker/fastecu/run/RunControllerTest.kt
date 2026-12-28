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
import org.junit.Assert.assertSame
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import org.junit.rules.Timeout

/** Behaves like the real core: asks to begin, then does what the test says. */
private class FakeCore : FlashCore {
    @Volatile var cancelled = CountDownLatch(1)
    var openFailure: RuntimeException? = null
    var written: ByteArray? = null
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

            override fun write(rom: ColtRom, file: ByteArray): RunResult {
                written = file
                return read(rom)
            }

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
    private val pending by lazy { PendingWrite(folder.root) }
    private val controller by lazy { RunController(core, lastRead, pending, worker) }
    private val readJob = Job.Read(ColtRom.KIB_384)
    private val file = RomFile.of("new.bin", FakeCore.ROM)!!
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

    private fun start() = controller.start(Job.Read(ColtRom.KIB_384), ::openPipe)

    private inline fun <reified T : RunState> await(noinline matches: (T) -> Boolean = { true }): T =
        runBlocking {
            withTimeout(5000) { controller.state.first { it is T && matches(it) } as T }
        }

    private fun startAndAccept() {
        assertTrue(start())
        await<RunState.ConfirmStart>()
        controller.answer(controller.state.value, true)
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
        assertEquals(readJob, await<RunState.ConfirmStart>().job)
        controller.answer(controller.state.value, true)
        assertEquals(RunState.Running(readJob, progress, cancelling = false, erased = false), await<RunState.Running> { it.progress != null })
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
        controller.answer(controller.state.value, false)
        await<RunState.Cancelled>()
        controller.dismiss(controller.state.value)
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
        controller.start(Job.Read(ColtRom.KIB_384)) {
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
        controller.dismiss(controller.state.value)
        assertTrue(controller.state.value is RunState.ConfirmStart)
        controller.answer(controller.state.value, false)
        await<RunState.Cancelled>()
        assertEquals(1, opened.get())
    }

    @Test
    fun aFailureIsShownAndLogged() {
        core.body = { RunResult.Failed(CoreError.DISCONNECTED, "unplugged") }
        startAndAccept()
        assertEquals(RunState.Failed(readJob, CoreError.DISCONNECTED, "unplugged"), await<RunState.Failed>())
        assertTrue(controller.log.value.last().contains("unplugged"))
    }

    @Test
    fun anAdapterThatDoesNotOpenIsDisconnected() {
        controller.start(Job.Read(ColtRom.KIB_384)) { throw IOException("no adapter") }
        assertEquals(RunState.Failed(readJob, CoreError.DISCONNECTED, "no adapter"), await<RunState.Failed>())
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

        val next = RunController(core, lastRead, pending, worker)
        assertEquals(done, next.state.value)
        assertArrayEquals(FakeCore.ROM, next.rom())
    }

    @Test
    fun aSavedReadIsNotRestored() {
        startAndAccept()
        await<RunState.ReadDone>()
        controller.setSaveState(controller.rom()!!, SaveState.SAVED)
        assertEquals(SaveState.SAVED, (controller.state.value as RunState.ReadDone).save)
        assertEquals(RunState.Idle, RunController(core, lastRead, pending, worker).state.value)
    }

    @Test
    fun anUnsavedReadIsNotReplacedByStarting() {
        startAndAccept()
        await<RunState.ReadDone>()
        assertFalse(start())

        controller.dismiss(controller.state.value)
        assertEquals(RunState.Idle, controller.state.value)
        assertNull(controller.rom())
        assertNull(lastRead.load())
        assertTrue(start())
        await<RunState.ConfirmStart>()
        controller.cancel()
    }

    @Test
    fun aReadThatCannotBeStoredCanStillBeSaved() {
        val controller = RunController(core, LastRead(folder.root.resolve("missing/folder")), pending, worker)
        folder.newFile("missing") // a file where the folder should be
        controller.start(Job.Read(ColtRom.KIB_384), ::openPipe)
        runBlocking { withTimeout(5000) { controller.state.first { it is RunState.ConfirmStart } } }
        controller.answer(controller.state.value, true)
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

    /** Like the real core: asks before the erase, then does what [afterwards] says. */
    private fun erasing(corrected: String = "no", afterwards: (RunHost) -> RunResult): (RunHost) -> RunResult = {
        if (it.onPrompt(CorePrompt.COLT_ERASE, mapOf("checksum_corrected" to corrected, "capacity_kib" to "384"))) {
            afterwards(it)
        } else {
            RunResult.Cancelled
        }
    }

    private fun startWrite(file: RomFile = this.file) = controller.start(Job.Write(file), ::openPipe)

    private fun writeUpToTheErase() {
        assertTrue(startWrite())
        await<RunState.ConfirmStart>()
        controller.answer(controller.state.value, true)
        await<RunState.ConfirmErase>()
    }

    private fun write() {
        writeUpToTheErase()
        controller.answer(controller.state.value, true)
    }

    private fun assertPending(expected: RomFile?) {
        val stored = pending.load()
        assertEquals(expected?.name, stored?.name)
        assertArrayEquals(expected?.bytes, stored?.bytes)
    }

    @Test
    fun aWriteAsksTwice() {
        core.body = erasing(corrected = "yes") { RunResult.Written }
        assertTrue(startWrite())
        assertEquals(Job.Write(file), await<RunState.ConfirmStart>().job)
        controller.answer(controller.state.value, true)

        val question = await<RunState.ConfirmErase>()
        assertSame(file, question.file)
        assertTrue(question.checksumCorrected)
        assertEquals("384", question.arguments["capacity_kib"])
        assertNull(pending.load())
        controller.answer(controller.state.value, true)

        assertSame(file, await<RunState.WriteDone>().file)
        assertSame(file.bytes, core.written)
        assertNull(pending.load())
        controller.dismiss(controller.state.value)
        assertEquals(RunState.Idle, controller.state.value)
    }

    @Test
    fun decliningEitherQuestionLeavesNothingBehind() {
        core.body = erasing { RunResult.Written }
        startWrite()
        await<RunState.ConfirmStart>()
        controller.answer(controller.state.value, false)
        assertEquals(Job.Write(file), await<RunState.Cancelled>().job)

        writeUpToTheErase()
        controller.answer(controller.state.value, false)
        await<RunState.Cancelled>()
        assertEquals(emptyList<String>(), folder.root.list()!!.toList())
    }

    @Test
    fun theRomIsKeptBeforeTheCoreMayErase() {
        core.body = erasing {
            assertPending(file)
            val running = controller.state.value as RunState.Running
            assertTrue(running.erased)
            RunResult.Written
        }
        write()
        await<RunState.WriteDone>()
    }

    @Test
    fun afterTheEraseEveryOtherOutcomeNeedsAWrite() {
        val outcomes =
            listOf<(RunHost) -> RunResult>(
                { RunResult.Failed(CoreError.TIMEOUT, "silent") },
                { throw IllegalStateException("broken") },
                { RunResult.Cancelled },
            )
        val errors = outcomes.map {
            core.body = erasing(afterwards = it)
            write()
            await<RunState.NeedsWrite>().also { assertPending(file) }.reason?.error
        }
        assertEquals(listOf(CoreError.TIMEOUT, CoreError.INTERNAL, null), errors)

        core.body = erasing { RunResult.Written }
        write()
        await<RunState.WriteDone>()
        assertPending(null)
    }

    @Test
    fun beforeTheEraseAFailureIsJustAFailure() {
        core.body = { RunResult.Failed(CoreError.INVALID_CONFIG, "no Colt ROM") }
        startWrite()
        await<RunState.ConfirmStart>()
        controller.answer(controller.state.value, true)
        assertEquals(RunState.Failed(Job.Write(file), CoreError.INVALID_CONFIG, "no Colt ROM"), await<RunState.Failed>())
        assertPending(null)
    }

    @Test
    fun aRetryThatStopsBeforeItsEraseStillNeedsAWrite() {
        core.body = erasing { RunResult.Cancelled }
        write()
        await<RunState.NeedsWrite>()

        val other = RomFile.of("other.bin", ByteArray(384 * 1024))!!
        assertTrue(startWrite(other))
        await<RunState.ConfirmStart>()
        controller.answer(controller.state.value, false)
        assertEquals("new.bin", await<RunState.NeedsWrite>().file?.name)
        assertPending(file)
    }

    @Test
    fun anUnfinishedWriteIsRestoredBeforeAnUnsavedRead() {
        lastRead.store(FakeCore.ROM)
        pending.prepare(file)
        pending.begin()

        val shown = controller.state.value as RunState.NeedsWrite
        assertEquals("new.bin", shown.file?.name)
        assertArrayEquals(file.bytes, shown.file?.bytes)
        assertNull(shown.reason)

        controller.dismiss(controller.state.value)
        assertTrue(controller.state.value is RunState.ReadDone)
        assertPending(null)
    }

    @Test
    fun aWriteKeepsAnUnsavedReadForLater() {
        lastRead.store(FakeCore.ROM)
        pending.prepare(file)
        pending.begin()
        core.body = erasing { RunResult.Written }
        write()
        await<RunState.WriteDone>()
        controller.dismiss(controller.state.value)
        assertTrue(controller.state.value is RunState.ReadDone)
        assertArrayEquals(FakeCore.ROM, controller.rom())
    }

    @Test
    fun needsWriteAllowsAWriteButNoRead() {
        core.body = erasing { RunResult.Cancelled }
        write()
        await<RunState.NeedsWrite>()
        assertFalse(start())
        assertTrue(startWrite())
        await<RunState.ConfirmStart>()
        controller.cancel()
        await<RunState.NeedsWrite>()
    }

    @Test
    fun anUnsavedReadBlocksAWrite() {
        startAndAccept()
        await<RunState.ReadDone>()
        assertFalse(startWrite())
    }

    @Test
    fun nothingStartsWhenTheRomCannotBeKept() {
        folder.newFile("missing") // a file where the folder should be
        val controller = RunController(core, lastRead, PendingWrite(folder.root.resolve("missing/folder")), worker)
        controller.start(Job.Write(file), ::openPipe)
        val failed = runBlocking { withTimeout(5000) { controller.state.first { it is RunState.Failed } } }
        assertEquals(CoreError.INTERNAL, (failed as RunState.Failed).error)
        assertEquals(0, opened.get())
    }

    @Test
    fun theEraseIsDeclinedWhenTheRomIsNoLongerKept() {
        var erased = false
        core.body = erasing {
            erased = true
            RunResult.Written
        }
        writeUpToTheErase()
        folder.root.listFiles()!!.forEach { it.delete() }
        controller.answer(controller.state.value, true)
        assertEquals(CoreError.INTERNAL, await<RunState.Failed>().error)
        assertFalse(erased)
    }

    @Test
    fun aCancelAroundTheEraseAnswerAgreesWithWhatIsKept() {
        core.body = erasing { core.waitForCancel() }
        repeat(20) {
            writeUpToTheErase()
            controller.answer(controller.state.value, true)
            controller.cancel()
            val end = await<RunState> { it is RunState.Cancelled || it is RunState.NeedsWrite }
            assertEquals(end is RunState.NeedsWrite, pending.load() != null)
            controller.dismiss(controller.state.value)
        }
    }

    @Test
    fun aReadNeverAcceptsAnErase() {
        var answer = true
        core.body = {
            answer = it.onPrompt(CorePrompt.COLT_ERASE, emptyMap())
            RunResult.Cancelled
        }
        startAndAccept()
        await<RunState.Cancelled>()
        assertFalse(answer)
    }

    @Test
    fun theNotificationCannotStopAnErasedEcu() {
        val finish = CountDownLatch(1)
        core.body = erasing {
            finish.await()
            RunResult.Written
        }
        write()
        await<RunState.Running> { it.erased }
        controller.cancelUnlessErased()
        assertFalse(core.isCancelled())
        finish.countDown()
        await<RunState.WriteDone>()

        writeUpToTheErase()
        controller.cancelUnlessErased()
        await<RunState.Cancelled>()
    }

    @Test
    fun aSecondTapDoesNotAcceptTheErase() {
        core.body = erasing { RunResult.Written }
        startWrite()
        val first = await<RunState.ConfirmStart>()
        controller.answer(first, true)
        val erase = await<RunState.ConfirmErase>()
        controller.answer(first, true)
        controller.answer(first, false)
        Thread.sleep(50)
        assertSame(erase, controller.state.value)
        assertNull(pending.load())
        controller.answer(erase, false)
        await<RunState.Cancelled>()
    }

    @Test
    fun aSecondCloseDoesNotDiscardAnUnsavedRead() {
        lastRead.store(FakeCore.ROM)
        pending.prepare(file)
        pending.begin()
        core.body = erasing { RunResult.Written }
        write()
        val done = await<RunState.WriteDone>()
        controller.dismiss(done)
        controller.dismiss(done)
        assertTrue(controller.state.value is RunState.ReadDone)
        assertArrayEquals(FakeCore.ROM, lastRead.load())
    }

    @Test
    fun aSmallerRomCannotFinishALargerWrite() {
        val large = RomFile.of("large.bin", ByteArray(512 * 1024))!!
        pending.prepare(large)
        pending.begin()
        assertFalse(startWrite(file))
        assertPending(large)
        assertTrue(startWrite(large))
        await<RunState.ConfirmStart>()
        controller.cancel()
        await<RunState.NeedsWrite>()
    }

    @Test
    fun aDamagedUnfinishedWriteStillNeedsAWrite() {
        pending.prepare(file)
        pending.begin()
        folder.root.listFiles()!!.single().writeBytes(byteArrayOf(0, 9, 1))
        assertNull((controller.state.value as RunState.NeedsWrite).file)

        core.body = erasing { RunResult.Written }
        startWrite()
        await<RunState.ConfirmStart>()
        controller.answer(controller.state.value, false)
        assertNull(await<RunState.NeedsWrite>().file)

        write()
        await<RunState.WriteDone>()
        assertFalse(pending.exists())
    }
}
