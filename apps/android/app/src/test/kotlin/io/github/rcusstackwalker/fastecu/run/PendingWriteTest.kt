package io.github.rcusstackwalker.fastecu.run

import io.github.rcusstackwalker.fastecu.core.ColtRom
import java.io.IOException
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertThrows
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

class PendingWriteTest {
    @get:Rule
    val folder = TemporaryFolder()

    private val pending by lazy { PendingWrite(folder.root) }

    private fun file(name: String, fill: Int) = RomFile.of(name, ByteArray(384 * 1024) { fill.toByte() })!!

    @Test
    fun onlyExactSizesAreRomFiles() {
        assertEquals(ColtRom.KIB_384, RomFile.of("a", ByteArray(393216))?.rom)
        assertEquals(ColtRom.KIB_512, RomFile.of("a", ByteArray(524288))?.rom)
        for (size in listOf(0, 393215, 393217, 524287, 524289)) {
            assertNull("$size", RomFile.of("a", ByteArray(size)))
        }
    }

    @Test
    fun aPreparedWriteIsNotPendingUntilItBegins() {
        pending.prepare(file("ünï code.bin", 1))
        assertNull(pending.load())
        pending.begin()
        assertEquals("ünï code.bin", pending.load()?.name)
        assertArrayEquals(ByteArray(393216) { 1 }, pending.load()?.bytes)
        pending.clear()
        assertNull(pending.load())
    }

    @Test
    fun abandoningAPreparedWriteKeepsTheOlderOne() {
        pending.prepare(file("old", 1))
        pending.begin()
        pending.prepare(file("new", 2))
        pending.abandon()
        assertEquals("old", pending.load()?.name)
        assertThrows(IOException::class.java) { pending.begin() }
    }

    @Test
    fun beginningSyncsTheFolderAfterTheRename() {
        var synced = false
        val pending = PendingWrite(folder.root) {
            assertEquals(folder.root.toPath(), it)
            assertEquals(listOf("pending-write.bin"), folder.root.list()!!.toList())
            synced = true
        }
        pending.prepare(file("new", 1))
        pending.begin()
        assertTrue(synced)
    }

    @Test
    fun aFolderThatCannotBeSyncedDoesNotBegin() {
        val pending = PendingWrite(folder.root) { throw IOException("no space") }
        pending.prepare(file("new", 1))
        assertThrows(IOException::class.java) { pending.begin() }
    }

    @Test
    fun aDamagedFileStillCountsAsPending() {
        pending.prepare(file("old", 1))
        pending.begin()
        folder.root.listFiles()!!.single().writeBytes(byteArrayOf(0, 9, 1))
        assertTrue(pending.exists())
        assertNull(pending.load())
    }
}
