package io.github.rcusstackwalker.fastecu

import android.app.Application
import io.github.rcusstackwalker.fastecu.adapter.AdapterSource
import io.github.rcusstackwalker.fastecu.adapter.UsbAdapterSource
import io.github.rcusstackwalker.fastecu.adapter.debugAdapters
import io.github.rcusstackwalker.fastecu.core.NativeFlashCore
import io.github.rcusstackwalker.fastecu.run.LastRead
import io.github.rcusstackwalker.fastecu.run.PendingWrite
import io.github.rcusstackwalker.fastecu.run.RomSaver
import io.github.rcusstackwalker.fastecu.run.RunController
import java.util.concurrent.Executors
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob

/** Holds what must outlive a screen: the read, its result and the adapters. */
class FastEcuApp : Application() {
    val controller by lazy {
        RunController(NativeFlashCore(), LastRead(noBackupFilesDir), PendingWrite(noBackupFilesDir), Executors.newSingleThreadExecutor())
    }
    val saver by lazy { RomSaver(controller, CoroutineScope(SupervisorJob() + Dispatchers.IO)) }
    val adapters: List<AdapterSource> by lazy { listOf(UsbAdapterSource(this)) + debugAdapters() }
}
