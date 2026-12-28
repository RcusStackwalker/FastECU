package io.github.rcusstackwalker.fastecu

/** ROMs that are made up. Both kinds of tests use them. */
object TestRom {
    private const val BALANCE_WORD = 0x3FFC0
    private const val AREA_CODE = 0x3FFCB
    private const val CORRECTION_WORDS = 0x3FFCE
    private const val CORRECTION_BYTES = 22
    private const val CHECKED_BYTES = 0x60000
    private const val WRITABLE_START = 0x8000

    /** What the simulator serves; see `apps/wire_server/simulated_pipe.h`. */
    fun simulated(sizeKib: Int) = ByteArray(sizeKib * 1024) { (it * 31 + (it shr 8)).toByte() }

    /** Differs from [simulated] nearly everywhere. Its checksum is wrong. */
    fun edited(sizeKib: Int) =
        ByteArray(sizeKib * 1024) { (it * 31 + (it shr 8)).inv().toByte() }.also { it[AREA_CODE] = 0xC2.toByte() }

    /** [rom] with the one word changed that makes its checksum right. */
    fun balanced(rom: ByteArray): ByteArray {
        val counted = rom.copyOf()
        counted.fill(0, CORRECTION_WORDS, CORRECTION_WORDS + CORRECTION_BYTES)
        val sum = (0 until CHECKED_BYTES step 4).fold(0xFFFF - 5) { sum, at -> sum + word(counted, at) }
        val balance = word(rom, BALANCE_WORD) + 0x5AA55AA5 - sum
        return rom.copyOf().also { for (i in 0..3) it[BALANCE_WORD + i] = (balance shr (24 - 8 * i)).toByte() }
    }

    /** The simulated ECU's flash after [rom] was written: its bootloader stays. */
    fun flashAfterWriting(rom: ByteArray): ByteArray =
        simulated(rom.size / 1024).copyOf(WRITABLE_START) + rom.copyOfRange(WRITABLE_START, rom.size)

    private fun word(rom: ByteArray, at: Int) =
        (0..3).fold(0) { word, i -> (word shl 8) or (rom[at + i].toInt() and 0xFF) }
}
