package io.github.rcusstackwalker.fastecu.run

import io.github.rcusstackwalker.fastecu.core.ColtRom
import java.security.MessageDigest

/** A file with the exact size of a Colt ROM. Only the core can tell whether it is one. */
class RomFile private constructor(val name: String, val bytes: ByteArray, val rom: ColtRom) {
    val sha256 = sha256(bytes)

    companion object {
        /** Null for any other size. */
        fun of(name: String, bytes: ByteArray): RomFile? =
            ColtRom.entries.find { it.sizeKib * 1024 == bytes.size }?.let { RomFile(name, bytes, it) }
    }
}

sealed interface Job {
    data class Read(val rom: ColtRom) : Job

    data class Write(val file: RomFile) : Job
}

internal fun sha256(data: ByteArray): String =
    MessageDigest.getInstance("SHA-256").digest(data).joinToString("") { "%02x".format(it) }
