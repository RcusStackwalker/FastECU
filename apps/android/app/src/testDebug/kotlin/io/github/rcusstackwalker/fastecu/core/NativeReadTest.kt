package io.github.rcusstackwalker.fastecu.core

import io.github.rcusstackwalker.fastecu.Simulator
import io.github.rcusstackwalker.fastecu.adapter.BytePipe
import io.github.rcusstackwalker.fastecu.adapter.TcpPipe
import java.lang.ref.WeakReference
import kotlin.concurrent.thread
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertSame
import org.junit.Assert.assertThrows
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.Timeout

private class RecordingHost(
    val progressed: (Progress) -> Unit = {},
    val logged: (String) -> Unit = {},
    val answer: (Int) -> Boolean = { it == CorePrompt.BEGIN },
) : ReadHost {
    val log = mutableListOf<String>()
    val progress = mutableListOf<Progress>()
    val prompts = mutableListOf<Int>()

    override fun onLog(level: Int, text: String) {
        log += text
        logged(text)
    }

    override fun onProgress(progress: Progress) {
        this.progress += progress
        progressed(progress)
    }

    override fun onPrompt(kind: Int, arguments: Map<String, String>): Boolean {
        prompts += kind
        return answer(kind)
    }
}

/** Counts what reaches the adapter, and can fail on demand. */
private class WatchedPipe(
    val pipe: BytePipe,
    val onRead: (Int) -> Unit = {},
    val onWrite: (Int) -> Unit = {},
) : BytePipe by pipe {
    var reads = 0
    var writes = 0

    override fun read(buffer: ByteArray, timeoutMs: Int): Int {
        onRead(++reads)
        return pipe.read(buffer, timeoutMs)
    }

    override fun write(data: ByteArray, timeoutMs: Int): Boolean {
        onWrite(++writes)
        return pipe.write(data, timeoutMs)
    }
}

class NativeReadTest {
    @get:Rule
    val limit: Timeout = Timeout.seconds(60)

    private class Broken : RuntimeException("broken")

    private val host = RecordingHost()

    private fun read(
        host: ReadHost,
        rom: ColtRom = ColtRom.KIB_384,
        options: List<String> = emptyList(),
        watch: (BytePipe) -> BytePipe = { it },
        before: (CoreRun) -> Unit = {},
    ): ReadResult =
        Simulator(*options.toTypedArray()).use { simulator ->
            watch(TcpPipe("127.0.0.1", simulator.port)).use { pipe ->
                NativeFlashCore().openRun(pipe, host).use { run ->
                    before(run)
                    run.read(rom)
                }
            }
        }

    @Test
    fun readsTheLargerSize() {
        val result = read(host, ColtRom.KIB_512)
        assertTrue("$result", result is ReadResult.Success)
        assertArrayEquals(Simulator.rom(512), (result as ReadResult.Success).rom)
    }

    @Test
    fun readsTheSmallerSizeAndReportsItsProgress() {
        val result = read(host, ColtRom.KIB_384)
        assertTrue("$result", result is ReadResult.Success)
        assertArrayEquals(Simulator.rom(384), (result as ReadResult.Success).rom)

        assertEquals(listOf(CorePrompt.BEGIN), host.prompts)

        assertTrue(host.log.toString(), host.log.any { it.contains("simulated 1.0") })
        for ((earlier, later) in host.progress.zipWithNext()) {
            assertTrue("$earlier then $later", later.index > earlier.index || later.done >= earlier.done)
        }
        val last = host.progress.last()
        assertEquals(last.count, last.index)
        assertEquals(last.total, last.done)
    }

    @Test
    fun decliningTheStartSendsNothing() {
        lateinit var pipe: WatchedPipe
        val result = read(RecordingHost(answer = { false }), watch = { WatchedPipe(it).also { w -> pipe = w } })

        assertEquals(ReadResult.Cancelled, result)
        assertEquals(0, pipe.reads + pipe.writes)
    }

    @Test
    fun cancelFromAnotherThreadStopsTheRead() {
        lateinit var run: CoreRun
        var cancelledAt = 0L
        val host =
            RecordingHost(
                progressed = {
                    if (cancelledAt == 0L && it.done > 0 && it.index == it.count) {
                        cancelledAt = System.nanoTime()
                        thread { run.cancel() }
                    }
                },
            )

        assertEquals(ReadResult.Cancelled, read(host, options = listOf("--delay-ms", "5"), before = { run = it }))
        assertTrue(cancelledAt != 0L)
        assertTrue(System.nanoTime() - cancelledAt < 5_000_000_000)
    }

    @Test
    fun cancelBeforeTheReadStopsIt() {
        assertEquals(ReadResult.Cancelled, read(host, before = { it.cancel() }))
        assertEquals(emptyList<Int>(), host.prompts)
    }

    @Test
    fun cancelAfterCloseIsHarmless() {
        lateinit var run: CoreRun
        read(
            host,
            before = {
                run = it
                it.cancel()
            },
        )
        run.cancel()
        run.close()
    }

    @Test
    fun aLostConnectionIsReported() {
        val result = read(host, options = listOf("--disconnect-after", "20"))
        assertTrue("$result", result is ReadResult.Failed && result.error == CoreError.DISCONNECTED)
        assertTrue((result as ReadResult.Failed).detail.isNotEmpty())
    }

    private fun assertSurfaces(host: (() -> Nothing) -> ReadHost, watch: (BytePipe, () -> Nothing) -> BytePipe) {
        val broken = Broken()
        val fail = { throw broken }
        val thrown = assertThrows(Broken::class.java) { read(host(fail), watch = { watch(it, fail) }) }
        assertSame(broken, thrown)
    }

    @Test
    fun anExceptionInOnLogSurfaces() = assertSurfaces({ RecordingHost(logged = { _ -> it() }) }, { p, _ -> p })

    @Test
    fun anExceptionInOnProgressSurfaces() =
        assertSurfaces({ RecordingHost(progressed = { _ -> it() }) }, { p, _ -> p })

    @Test
    fun anExceptionInOnPromptSurfaces() = assertSurfaces({ RecordingHost(answer = { _ -> it() }) }, { p, _ -> p })

    @Test
    fun anExceptionInReadSurfaces() =
        assertSurfaces({ RecordingHost() }, { p, fail -> WatchedPipe(p, onRead = { if (it == 30) fail() }) })

    @Test
    fun anExceptionInWriteSurfaces() =
        assertSurfaces({ RecordingHost() }, { p, fail -> WatchedPipe(p, onWrite = { if (it == 30) fail() }) })

    @Test
    fun theRunStopsSoonAfterAnException() {
        lateinit var pipe: WatchedPipe
        assertThrows(Broken::class.java) {
            read(
                RecordingHost(progressed = { if (it.done > 0) throw Broken() }),
                watch = { WatchedPipe(it).also { w -> pipe = w } },
            )
        }
        assertTrue("${pipe.writes} writes", pipe.writes < 50)
    }

    @Test
    fun aPipeThatClaimsTooManyBytesFailsTheRead() {
        val result =
            read(
                host,
                watch = {
                    object : BytePipe by it {
                        override fun read(buffer: ByteArray, timeoutMs: Int) = buffer.size + 1
                    }
                },
            )
        assertTrue("$result", result is ReadResult.Failed)
    }

    @Test
    fun callbacksDoNotKeepTheirArgumentsAlive() {
        val seen = mutableMapOf<String, WeakReference<Any>>()
        var alive: Set<String>? = null
        lateinit var run: CoreRun
        val host =
            object : ReadHost {
                override fun onLog(level: Int, text: String) {
                    seen.putIfAbsent("log text", WeakReference(text))
                }

                override fun onProgress(progress: Progress) {
                    seen.putIfAbsent("phase", WeakReference(progress.phase))
                }

                override fun onPrompt(kind: Int, arguments: Map<String, String>) = true
            }
        val watch = { pipe: BytePipe ->
            object : BytePipe by pipe {
                var writes = 0

                override fun read(buffer: ByteArray, timeoutMs: Int): Int {
                    seen.putIfAbsent("read buffer", WeakReference(buffer))
                    return pipe.read(buffer, timeoutMs)
                }

                override fun write(data: ByteArray, timeoutMs: Int): Boolean {
                    seen.putIfAbsent("written data", WeakReference(data))
                    if (++writes == 100) {
                        System.gc()
                        alive = seen.filterValues { it.get() != null }.keys
                        run.cancel()
                    }
                    return pipe.write(data, timeoutMs)
                }
            }
        }

        assertEquals(ReadResult.Cancelled, read(host, watch = watch, before = { run = it }))
        assertEquals(setOf("log text", "phase", "read buffer", "written data"), seen.keys)
        assertEquals(emptySet<String>(), alive)
    }

    @Test
    fun refusesAnotherInterfaceVersion() {
        val core = NativeFlashCore(version = { NativeCore.API_VERSION + 1 })
        val pipe =
            object : BytePipe {
                override fun read(buffer: ByteArray, timeoutMs: Int) = -1

                override fun write(data: ByteArray, timeoutMs: Int) = false

                override fun close() = Unit
            }
        assertThrows(IllegalStateException::class.java) { core.openRun(pipe, host) }
    }
}
