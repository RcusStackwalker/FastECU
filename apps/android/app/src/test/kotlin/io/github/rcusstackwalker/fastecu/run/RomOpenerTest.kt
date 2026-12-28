package io.github.rcusstackwalker.fastecu.run

import java.io.IOException
import java.io.InputStream
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

/** Everything runs on the test's thread, so each call has finished when it returns. */
class RomOpenerTest {
    private val opener = RomOpener(CoroutineScope(Dispatchers.Unconfined))

    private fun open(input: () -> InputStream?): PickedFile {
        opener.open(
            object : RomSource {
                override fun name() = "new.bin"

                override fun input() = input()
            },
        )
        return opener.picked.value
    }

    @Test
    fun aRomFileIsReadWhole() {
        val rom = ByteArray(512 * 1024) { it.toByte() }
        val ready = open { rom.inputStream() } as PickedFile.Ready
        assertEquals("new.bin", ready.file.name)
        assertArrayEquals(rom, ready.file.bytes)

        opener.done()
        assertEquals(PickedFile.None, opener.picked.value)
    }

    @Test
    fun anotherSizeIsRefused() {
        assertEquals(PickedFile.WrongSize, open { ByteArray(1000).inputStream() })
        assertEquals(PickedFile.WrongSize, open { ByteArray(512 * 1024 + 1).inputStream() })
    }

    @Test
    fun anEndlessFileIsNotReadToItsEnd() {
        var served = 0L
        val endless =
            object : InputStream() {
                override fun read(): Int = 0

                override fun read(buffer: ByteArray, offset: Int, length: Int): Int = length.also { served += it }
            }
        assertEquals(PickedFile.WrongSize, open { endless })
        assertTrue("$served", served < 1024 * 1024)
    }

    @Test
    fun aFileThatCannotBeReadIsReported() {
        for (error in listOf(IOException(), SecurityException(), UnsupportedOperationException())) {
            assertEquals("$error", PickedFile.Unreadable, open { throw error })
        }
        assertEquals(PickedFile.Unreadable, open { null })
    }
}
