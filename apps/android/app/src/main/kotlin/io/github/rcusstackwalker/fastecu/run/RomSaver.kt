package io.github.rcusstackwalker.fastecu.run

import android.content.ContentResolver
import android.net.Uri
import java.io.IOException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.launch

/** Writes the ROM to where the operator chose, and reads it back before calling it saved. */
class RomSaver(
    private val controller: RunController,
    private val resolver: ContentResolver,
    private val scope: CoroutineScope,
) {
    private val mutableFailed = MutableStateFlow(false)

    /** The last attempt failed; the ROM is still in [controller]. */
    val failed: StateFlow<Boolean> = mutableFailed.asStateFlow()

    fun save(uri: Uri) {
        val rom = controller.rom() ?: return
        mutableFailed.value = false
        scope.launch {
            if (writeAndCompare(uri, rom)) {
                controller.markSaved()
            } else {
                mutableFailed.value = true
            }
        }
    }

    fun forgetFailure() {
        mutableFailed.value = false
    }

    private fun writeAndCompare(uri: Uri, rom: ByteArray): Boolean =
        try {
            // "wt" also shortens a longer file that is being replaced.
            resolver.openOutputStream(uri, "wt")?.use { it.write(rom) }
            resolver.openInputStream(uri)?.use { it.readBytes().contentEquals(rom) } == true
        } catch (_: IOException) {
            false
        } catch (_: SecurityException) {
            false // a document provider withdrew its permission
        }
}
