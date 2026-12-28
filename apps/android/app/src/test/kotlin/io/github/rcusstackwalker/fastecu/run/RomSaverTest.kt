package io.github.rcusstackwalker.fastecu.run

import io.github.rcusstackwalker.fastecu.adapter.BytePipe
import io.github.rcusstackwalker.fastecu.core.ColtRom
import io.github.rcusstackwalker.fastecu.core.CoreRun
import io.github.rcusstackwalker.fastecu.core.FlashCore
import io.github.rcusstackwalker.fastecu.core.RunResult
import java.io.ByteArrayOutputStream
import java.io.IOException
import java.io.InputStream
import java.io.OutputStream
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

private object NoPipe : BytePipe {
    override fun read(buffer: ByteArray, timeoutMs: Int) = 0

    override fun write(data: ByteArray, timeoutMs: Int) = true

    override fun close() = Unit
}

/** Keeps what is written. [beforeCheck] runs between writing and reading back. */
private class FakePlace(private val beforeCheck: () -> Unit = {}, private val change: (ByteArray) -> ByteArray = { it }) :
    SavePlace {
    val written = ByteArrayOutputStream()

    override fun output(): OutputStream = written

    override fun input(): InputStream {
        beforeCheck()
        return change(written.toByteArray()).inputStream()
    }
}

/** Everything runs on the test's thread, so each call has finished when it returns. */
class RomSaverTest {
    @get:Rule
    val folder = TemporaryFolder()

    private var seed = 0
    private val core = FlashCore { _, _ ->
        object : CoreRun {
            override fun read(rom: ColtRom): RunResult {
                seed++
                return RunResult.Read(ByteArray(rom.sizeKib * 1024) { (it + seed).toByte() })
            }

            override fun write(rom: ColtRom, file: ByteArray) = RunResult.Written

            override fun cancel() = Unit

            override fun close() = Unit
        }
    }
    private val lastRead by lazy { LastRead(folder.root) }
    private val controller by lazy { RunController(core, lastRead, PendingWrite(folder.root)) { it.run() } }
    private val saver by lazy { RomSaver(controller, CoroutineScope(Dispatchers.Unconfined)) }

    private fun readRom() = controller.start(Job.Read(ColtRom.KIB_384)) { NoPipe }

    private fun saveState() = (controller.state.value as RunState.ReadDone).save

    private fun failsWith(error: Exception) =
        object : SavePlace {
            override fun output(): OutputStream = throw error

            override fun input(): InputStream? = null
        }

    @Test
    fun aSavedRomIsNoLongerKept() {
        readRom()
        val place = FakePlace()
        val rom = controller.rom()
        saver.save(place)
        assertEquals(SaveState.SAVED, saveState())
        assertArrayEquals(rom, place.written.toByteArray())
        assertNull(lastRead.load())
    }

    @Test
    fun theScreenCanTellThatASaveIsRunning() {
        readRom()
        var during: SaveState? = null
        saver.save(FakePlace(beforeCheck = { during = saveState() }))
        assertEquals(SaveState.SAVING, during)
    }

    @Test
    fun anyFailureKeepsTheRomAndAllowsAnotherTry() {
        readRom()
        for (error in listOf(IOException(), SecurityException(), UnsupportedOperationException(), IllegalArgumentException())) {
            saver.save(failsWith(error))
            assertEquals("$error", SaveState.FAILED, saveState())
            assertNotNull(lastRead.load())
        }
        saver.save(FakePlace())
        assertEquals(SaveState.SAVED, saveState())
    }

    @Test
    fun aFileThatDiffersIsNotSaved() {
        readRom()
        saver.save(FakePlace(change = { it.copyOf(it.size - 1) }))
        assertEquals(SaveState.FAILED, saveState())
    }

    @Test
    fun aLateSaveDoesNotTouchTheNextRom() {
        for (complete in listOf(true, false)) {
            controller.dismiss(controller.state.value)
            readRom()
            val readAnother = {
                controller.dismiss(controller.state.value)
                readRom()
                Unit
            }
            saver.save(FakePlace(readAnother) { if (complete) it else ByteArray(0) })
            assertEquals(SaveState.NOT_SAVED, saveState())
            assertArrayEquals(controller.rom(), lastRead.load())
        }
    }

    @Test
    fun aLateFailureDoesNotUndoASave() {
        readRom()
        // Two saves of one ROM, of which the slow one fails last.
        controller.setSaveState(controller.rom()!!, SaveState.SAVED)
        controller.setSaveState(controller.rom()!!, SaveState.FAILED)
        assertEquals(SaveState.SAVED, saveState())
    }
}
