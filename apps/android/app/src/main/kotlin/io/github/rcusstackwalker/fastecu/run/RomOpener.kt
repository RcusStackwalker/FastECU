package io.github.rcusstackwalker.fastecu.run

import android.content.ContentResolver
import android.net.Uri
import android.provider.OpenableColumns
import java.io.IOException
import java.io.InputStream
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.launch

/** A file that the operator picked. Both functions may throw anything. */
interface RomSource {
    fun name(): String?

    fun input(): InputStream?
}

class DocumentSource(private val resolver: ContentResolver, private val uri: Uri) : RomSource {
    override fun name(): String? =
        resolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)?.use {
            if (it.moveToFirst()) it.getString(0) else null
        } ?: uri.lastPathSegment

    override fun input(): InputStream? = resolver.openInputStream(uri)
}

sealed interface PickedFile {
    data object None : PickedFile

    data object Opening : PickedFile

    data class Ready(val file: RomFile) : PickedFile

    data object WrongSize : PickedFile

    /** A smaller ROM than the unfinished write needs. */
    data object TooSmall : PickedFile

    data object Unreadable : PickedFile
}

/** Reads the file to write. The provider may be slow, so the screen waits for [PickedFile.Ready]. */
class RomOpener(private val scope: CoroutineScope) {
    private val mutablePicked = MutableStateFlow<PickedFile>(PickedFile.None)
    val picked: StateFlow<PickedFile> = mutablePicked.asStateFlow()

    fun open(source: RomSource) {
        mutablePicked.value = PickedFile.Opening
        scope.launch { mutablePicked.value = read(source) }
    }

    /** The picked file, or the message about it, was dealt with. */
    fun done() {
        mutablePicked.value = PickedFile.None
    }

    fun refuse() {
        mutablePicked.value = PickedFile.TooSmall
    }

    private fun read(source: RomSource): PickedFile =
        try {
            val bytes = (source.input() ?: throw IOException("no file")).use(::readBounded)
            RomFile.of(source.name() ?: "ROM", bytes)?.let { PickedFile.Ready(it) } ?: PickedFile.WrongSize
        } catch (_: Exception) {
            // Another app provides the file, and Android rethrows its exceptions here.
            PickedFile.Unreadable
        }

    /** At most one byte more than the largest ROM, however long the file is. */
    private fun readBounded(input: InputStream): ByteArray {
        val buffer = ByteArray(LARGEST_ROM + 1)
        var size = 0
        while (size < buffer.size) {
            val count = input.read(buffer, size, buffer.size - size)
            if (count < 0) {
                break
            }
            size += count
        }
        return buffer.copyOf(size)
    }

    private companion object {
        const val LARGEST_ROM = 512 * 1024
    }
}
