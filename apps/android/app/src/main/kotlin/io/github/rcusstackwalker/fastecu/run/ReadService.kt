package io.github.rcusstackwalker.fastecu.run

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.graphics.drawable.Icon
import android.os.IBinder
import android.os.PowerManager
import io.github.rcusstackwalker.fastecu.FastEcuApp
import io.github.rcusstackwalker.fastecu.MainActivity
import io.github.rcusstackwalker.fastecu.R
import io.github.rcusstackwalker.fastecu.core.ColtRom
import java.io.IOException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.launch

/** Keeps the phone awake and the app running for the length of one read. */
class ReadService : Service() {
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main)
    private val controller by lazy { (application as FastEcuApp).controller }
    private val notifications by lazy { getSystemService(NotificationManager::class.java) }
    private val wakeLock by lazy {
        getSystemService(PowerManager::class.java).newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "FastECU:read")
    }

    override fun onBind(intent: Intent): IBinder? = null

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        if (intent?.action == ACTION_CANCEL) {
            controller.cancel()
            return START_NOT_STICKY
        }
        notifications.createNotificationChannel(
            NotificationChannel(CHANNEL, getString(R.string.channel_reading), NotificationManager.IMPORTANCE_LOW),
        )
        val rom = intent?.getStringExtra(EXTRA_ROM)?.let(ColtRom::valueOf)
        try {
            startForeground(NOTIFICATION_ID, notification(null), ServiceInfo.FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE)
        } catch (e: SecurityException) {
            // Android allows this service only while the app may use an adapter, so
            // the adapter was unplugged as the operator pressed the button.
            rom?.let { controller.start(Job.Read(it)) { throw IOException("the adapter is gone", e) } }
            stopSelf()
            return START_NOT_STICKY
        }
        val adapter = (application as FastEcuApp).adapters.getOrNull(intent?.getIntExtra(EXTRA_ADAPTER, -1) ?: -1)
        if (rom != null && adapter != null && controller.start(Job.Read(rom), adapter::open)) {
            wakeLock.acquire(LONGEST_READ_MS)
            scope.launch { controller.state.collect(::show) }
        } else if (!isActive(controller.state.value)) {
            stopSelf()
        }
        return START_NOT_STICKY
    }

    override fun onDestroy() {
        scope.cancel()
        if (wakeLock.isHeld) {
            wakeLock.release()
        }
        super.onDestroy()
    }

    private fun show(state: RunState) {
        if (isActive(state)) {
            notifications.notify(NOTIFICATION_ID, notification(state))
        } else {
            stopForeground(STOP_FOREGROUND_REMOVE)
            stopSelf()
        }
    }

    private fun notification(state: RunState?): Notification {
        val progress = (state as? RunState.Running)?.progress
        val open = PendingIntent.getActivity(this, 0, Intent(this, MainActivity::class.java), IMMUTABLE)
        val cancel =
            PendingIntent.getService(this, 0, Intent(this, ReadService::class.java).setAction(ACTION_CANCEL), IMMUTABLE)
        return Notification.Builder(this, CHANNEL)
            .setSmallIcon(R.drawable.ic_chip)
            .setContentTitle(getString(R.string.notification_reading))
            .setContentText(progress?.phase)
            .setProgress(progress?.total ?: 0, progress?.done ?: 0, progress == null || progress.total == 0)
            .setContentIntent(open)
            .setOngoing(true)
            .setOnlyAlertOnce(true)
            .addAction(
                Notification.Action.Builder(
                        Icon.createWithResource(this, R.drawable.ic_chip),
                        getString(R.string.cancel),
                        cancel,
                    )
                    .build(),
            )
            .build()
    }

    companion object {
        private const val CHANNEL = "reading"
        private const val NOTIFICATION_ID = 1
        private const val ACTION_CANCEL = "cancel"
        private const val EXTRA_ROM = "rom"
        private const val EXTRA_ADAPTER = "adapter"
        private const val IMMUTABLE = PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT

        // A 512 KiB read takes under seven minutes. This only ends a wake lock
        // that something else failed to release.
        private const val LONGEST_READ_MS = 30 * 60 * 1000L

        private fun isActive(state: RunState) = state is RunState.Running || state is RunState.ConfirmStart

        /** [adapter] is an index into [FastEcuApp.adapters]. */
        fun start(context: Context, rom: ColtRom, adapter: Int) {
            context.startForegroundService(
                Intent(context, ReadService::class.java).putExtra(EXTRA_ROM, rom.name).putExtra(EXTRA_ADAPTER, adapter),
            )
        }
    }
}
