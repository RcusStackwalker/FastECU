package io.github.rcusstackwalker.fastecu.run

import java.io.DataInputStream
import java.io.DataOutputStream
import java.io.File
import java.io.FileOutputStream
import java.io.IOException
import java.nio.channels.FileChannel
import java.nio.file.Files
import java.nio.file.Path
import java.nio.file.StandardCopyOption
import java.nio.file.StandardOpenOption

/**
 * The ROM of a write from the moment its erase is accepted until it succeeds,
 * kept in the app's own storage. An erased ECU needs it, whatever became of the
 * operator's file or of this app.
 */
class PendingWrite(private val directory: File, private val syncFolder: (Path) -> Unit = ::sync) {
    private val file = File(directory, "pending-write.bin").toPath()
    private val prepared = File(directory, "pending-write.tmp").toPath()

    /** Stores [rom] without replacing the pending one yet. Throws [IOException] when it cannot be kept. */
    fun prepare(rom: RomFile) {
        FileOutputStream(prepared.toFile()).use {
            val output = DataOutputStream(it)
            output.writeUTF(rom.name.take(MAX_NAME))
            output.write(rom.bytes)
            it.fd.sync()
        }
    }

    /**
     * Makes the prepared ROM the pending one, also for a phone that loses power right
     * after. Throws [IOException] when that is not certain.
     */
    fun begin() {
        Files.move(prepared, file, StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING)
        syncFolder(directory.toPath())
    }

    /** Forgets a prepared ROM that did not begin. */
    fun abandon() = delete(prepared)

    /** Whether a write is pending, even if its ROM cannot be read any more. */
    fun exists(): Boolean = Files.exists(file)

    /** Null when no write is pending, or its ROM is damaged. */
    fun load(): RomFile? =
        try {
            if (exists()) {
                DataInputStream(Files.newInputStream(file)).use { RomFile.of(it.readUTF(), it.readBytes()) }
            } else {
                null
            }
        } catch (_: IOException) {
            null
        }

    fun clear() = delete(file)

    private fun delete(path: Path) {
        try {
            Files.deleteIfExists(path)
        } catch (_: IOException) {
            // The next launch offers the write again, which the operator can close.
        }
    }

    private companion object {
        const val MAX_NAME = 1000 // writeUTF takes 65535 bytes, up to 3 for each character

        fun sync(folder: Path) = FileChannel.open(folder, StandardOpenOption.READ).use { it.force(true) }
    }
}
