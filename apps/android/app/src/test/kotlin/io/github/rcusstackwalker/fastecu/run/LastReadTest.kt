package io.github.rcusstackwalker.fastecu.run

import java.io.File
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

class LastReadTest {
    @get:Rule
    val folder = TemporaryFolder()

    private val rom = ByteArray(384 * 1024) { it.toByte() }

    @Test
    fun keepsTheRomForTheNextLaunch() {
        LastRead(folder.root).store(rom)
        assertArrayEquals(rom, LastRead(folder.root).load())
    }

    @Test
    fun clearForgetsTheRom() {
        val lastRead = LastRead(folder.root)
        lastRead.store(rom)
        lastRead.clear()
        assertNull(lastRead.load())
        assertTrue(folder.root.list()!!.isEmpty())
    }

    @Test
    fun nothingStoredIsNull() = assertNull(LastRead(folder.root).load())

    @Test
    fun aHalfWrittenFileIsIgnored() {
        LastRead(folder.root).store(rom)
        val file = folder.root.listFiles()!!.single()

        // As if the phone lost power while writing: first the temporary file ...
        val temporary = File(folder.root, file.name + ".tmp")
        file.renameTo(temporary)
        assertNull(LastRead(folder.root).load())

        // ... then a file cut short.
        file.writeBytes(rom.copyOf(1000))
        assertNull(LastRead(folder.root).load())
    }
}
