package io.github.rcusstackwalker.fastecu.run

import android.content.ContentResolver
import android.net.Uri
import java.io.InputStream
import java.io.OutputStream
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.launch

/** A file that the operator chose. Both functions may throw anything. */
interface SavePlace {
    fun output(): OutputStream?

    fun input(): InputStream?
}

class DocumentPlace(private val resolver: ContentResolver, private val uri: Uri) : SavePlace {
    // "wt" also shortens a longer file that is being replaced.
    override fun output(): OutputStream? = resolver.openOutputStream(uri, "wt")

    override fun input(): InputStream? = resolver.openInputStream(uri)
}

/** Writes the ROM to where the operator chose, and reads it back before calling it saved. */
class RomSaver(private val controller: RunController, private val scope: CoroutineScope) {
    fun save(place: SavePlace) {
        val rom = controller.rom() ?: return
        controller.setSaveState(rom, SaveState.SAVING)
        scope.launch {
            controller.setSaveState(rom, if (writeAndCompare(place, rom)) SaveState.SAVED else SaveState.FAILED)
        }
    }

    private fun writeAndCompare(place: SavePlace, rom: ByteArray): Boolean =
        try {
            place.output()?.use { it.write(rom) }
            place.input()?.use { it.readBytes().contentEquals(rom) } == true
        } catch (_: Exception) {
            // Another app provides the file, and Android rethrows its exceptions here.
            false
        }
}
