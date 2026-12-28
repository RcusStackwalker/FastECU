package io.github.rcusstackwalker.fastecu.core

import io.github.rcusstackwalker.fastecu.Simulator
import io.github.rcusstackwalker.fastecu.TestRom
import io.github.rcusstackwalker.fastecu.adapter.TcpPipe
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertSame
import org.junit.Assert.assertThrows
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.Timeout

class NativeWriteTest {
    @get:Rule
    val limit: Timeout = Timeout.seconds(60)

    private val size = ColtRom.KIB_512
    private val file = TestRom.edited(size.sizeKib)
    private val written = TestRom.flashAfterWriting(TestRom.balanced(file))
    private val accepting = RecordingHost(answer = { true })

    private fun <T> withEcu(vararg options: String, body: (Simulator) -> T): T =
        Simulator("--keep-flash", "1", *options).use(body)

    private fun <T> run(ecu: Simulator, host: RunHost, body: (CoreRun) -> T): T =
        TcpPipe("127.0.0.1", ecu.port).use { pipe -> NativeFlashCore().openRun(pipe, host).use(body) }

    private fun flash(ecu: Simulator) = (run(ecu, RecordingHost()) { it.read(size) } as RunResult.Read).rom

    @Test
    fun writesTheRomWithItsChecksumCorrected() = withEcu { ecu ->
        assertEquals(RunResult.Written, run(ecu, accepting) { it.write(size, file) })

        assertArrayEquals(written, flash(ecu))
        assertArrayEquals("the caller's file", TestRom.edited(size.sizeKib), file)
        assertEquals(listOf(CorePrompt.BEGIN, CorePrompt.COLT_ERASE), accepting.prompts)
    }

    @Test
    fun theEraseQuestionCarriesItsArguments() = withEcu { ecu ->
        for ((rom, corrected) in listOf(file to "yes", TestRom.balanced(file) to "no")) {
            val host = RecordingHost(answer = { it == CorePrompt.BEGIN })
            run(ecu, host) { it.write(size, rom) }
            assertEquals(
                mapOf(
                    "capacity_kib" to "512",
                    "writable_start_hex" to "0x8000",
                    "rom_end_hex" to "0x80000",
                    "checksum_corrected" to corrected,
                ),
                host.arguments[CorePrompt.COLT_ERASE],
            )
        }
    }

    @Test
    fun decliningTheEraseLeavesTheFlashAlone() = withEcu { ecu ->
        val host = RecordingHost(answer = { it == CorePrompt.BEGIN })
        assertEquals(RunResult.Cancelled, run(ecu, host) { it.write(size, file) })
        assertArrayEquals(TestRom.simulated(size.sizeKib), flash(ecu))
    }

    @Test
    fun aWriteThatLostItsConnectionCanBeRepeated() = withEcu("--disconnect-after-erase", "100") { ecu ->
        val lost = run(ecu, accepting) { it.write(size, file) }
        assertTrue("$lost", lost is RunResult.Failed && lost.error == CoreError.DISCONNECTED)

        assertEquals(RunResult.Written, run(ecu, accepting) { it.write(size, file) })
        assertArrayEquals(written, flash(ecu))
    }

    @Test
    fun aCancelDuringTheWriteStopsIt() = withEcu { ecu ->
        lateinit var current: CoreRun
        val host =
            RecordingHost(
                progressed = { if (it.index == it.count && it.done > 0) current.cancel() },
                answer = { true },
            )
        val result =
            run(ecu, host) {
                current = it
                it.write(size, file)
            }
        assertEquals(RunResult.Cancelled, result)
        assertTrue(host.progress.last().let { it.done < it.total })
    }

    @Test
    fun aFileThatIsNoColtRomIsRefused() = withEcu { ecu ->
        val result = run(ecu, accepting) { it.write(size, ByteArray(size.sizeKib * 1024)) }
        assertTrue("$result", result is RunResult.Failed && result.error == CoreError.INVALID_CONFIG)
        assertEquals(emptyList<Int>(), accepting.prompts)
    }

    @Test
    fun anExceptionDuringAWriteSurfaces() {
        withEcu { ecu ->
            val broken = IllegalStateException("broken")
            val host = RecordingHost(progressed = { if (it.done > 0) throw broken }, answer = { true })
            val thrown = assertThrows(IllegalStateException::class.java) { run(ecu, host) { it.write(size, file) } }
            assertSame(broken, thrown)
        }
    }
}
