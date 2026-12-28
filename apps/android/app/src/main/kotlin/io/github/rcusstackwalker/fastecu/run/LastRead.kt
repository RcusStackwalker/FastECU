package io.github.rcusstackwalker.fastecu.run

import io.github.rcusstackwalker.fastecu.core.ColtRom
import java.io.File
import java.io.FileOutputStream
import java.io.IOException
import java.nio.file.Files

/**
 * The ROM just read, kept in the app's own storage until the operator saves or
 * discards it. Android may end the app while the file picker is open.
 */
class LastRead(private val directory: File) {
    private val file = File(directory, "last-read.bin")
    private val temporary = File(directory, "last-read.bin.tmp")

    /** Throws [IOException] when the ROM cannot be kept. */
    fun store(rom: ByteArray) {
        FileOutputStream(temporary).use {
            it.write(rom)
            it.fd.sync()
        }
        if (!temporary.renameTo(file)) {
            throw IOException("cannot rename $temporary")
        }
    }

    /** Null when nothing complete is stored. */
    fun load(): ByteArray? =
        try {
            file.takeIf { it.exists() }?.readBytes()?.takeIf { rom ->
                ColtRom.entries.any { it.sizeKib * 1024 == rom.size }
            }
        } catch (_: IOException) {
            null
        }

    fun clear() {
        try {
            Files.deleteIfExists(file.toPath())
            Files.deleteIfExists(temporary.toPath())
        } catch (_: IOException) {
            // The next launch offers this ROM again, which loses nothing.
        }
    }
}
