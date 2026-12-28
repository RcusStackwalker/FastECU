package io.github.rcusstackwalker.fastecu.run

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Intent
import android.content.pm.ServiceInfo
import android.graphics.drawable.Icon
import android.os.IBinder
import android.os.PowerManager
import io.github.rcusstackwalker.fastecu.FastEcuApp
import io.github.rcusstackwalker.fastecu.MainActivity
import io.github.rcusstackwalker.fastecu.R
import io.github.rcusstackwalker.fastecu.adapter.AdapterSource
import java.io.IOException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.launch

class RunRequest(val job: Job, val adapter: AdapterSource)

/** Keeps the phone awake and the app running for the length of one run. */
class RunService : Service() {
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main)
    private val controller by lazy { (application as FastEcuApp).controller }
    private val notifications by lazy { getSystemService(NotificationManager::class.java) }
    private val wakeLock by lazy {
        getSystemService(PowerManager::class.java).newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "FastECU:run")
    }

    override fun onBind(intent: Intent): IBinder? = null

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        if (intent?.action == ACTION_CANCEL) {
            controller.cancelUnlessErased()
            stopIfIdle()
            return START_NOT_STICKY
        }
        notifications.createNotificationChannel(
            NotificationChannel(CHANNEL, getString(R.string.channel_runs), NotificationManager.IMPORTANCE_LOW),
        )
        val request = (application as FastEcuApp).requested.getAndSet(null)
        try {
            startForeground(
                NOTIFICATION_ID,
                notification(controller.state.value),
                ServiceInfo.FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE,
            )
        } catch (e: SecurityException) {
            // Android allows this service only while the app may use an adapter, so
            // the adapter was unplugged as the operator pressed the button.
            request?.let { controller.start(it.job) { throw IOException("the adapter is gone", e) } }
            stopSelf()
            return START_NOT_STICKY
        }
        if (request != null && controller.start(request.job, request.adapter::open)) {
            scope.launch { controller.state.collect(::show) }
        } else {
            stopIfIdle()
        }
        return START_NOT_STICKY
    }

    private fun stopIfIdle() {
        if (!isActive(controller.state.value)) {
            stopSelf()
        }
    }

    override fun onDestroy() {
        scope.cancel()
        releaseWakeLock()
        super.onDestroy()
    }

    private fun show(state: RunState) {
        // An open question has not touched the ECU yet, and may stay open for long.
        if (state !is RunState.Running) {
            releaseWakeLock()
        } else if (!wakeLock.isHeld) {
            wakeLock.acquire(LONGEST_RUN_MS)
        }
        if (isActive(state)) {
            notifications.notify(NOTIFICATION_ID, notification(state))
        } else {
            stopForeground(STOP_FOREGROUND_REMOVE)
            stopSelf()
        }
    }

    private fun releaseWakeLock() {
        if (wakeLock.isHeld) {
            wakeLock.release()
        }
    }

    private fun notification(state: RunState): Notification {
        val running = state as? RunState.Running
        val progress = running?.progress
        val writes = running?.job is Job.Write || state is RunState.ConfirmErase
        val open = PendingIntent.getActivity(this, 0, Intent(this, MainActivity::class.java), IMMUTABLE)
        val builder =
            Notification.Builder(this, CHANNEL)
                .setSmallIcon(R.drawable.ic_chip)
                .setContentTitle(getString(if (writes) R.string.notification_writing else R.string.notification_reading))
                .setContentText(progress?.phase)
                .setProgress(progress?.total ?: 0, progress?.done ?: 0, progress == null || progress.total == 0)
                .setContentIntent(open)
                .setOngoing(true)
                .setOnlyAlertOnce(true)
        // Stopping after the erase needs a question, which only the screen can ask.
        if (running?.erased != true) {
            builder.addAction(cancelAction())
        }
        return builder.build()
    }

    private fun cancelAction(): Notification.Action {
        val cancel =
            PendingIntent.getService(this, 0, Intent(this, RunService::class.java).setAction(ACTION_CANCEL), IMMUTABLE)
        return Notification.Action.Builder(
                Icon.createWithResource(this, R.drawable.ic_chip),
                getString(R.string.cancel),
                cancel,
            )
            .build()
    }

    companion object {
        private const val CHANNEL = "reading"
        private const val NOTIFICATION_ID = 1
        private const val ACTION_CANCEL = "cancel"
        private const val IMMUTABLE = PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT

        // A 512 KiB read takes under seven minutes. This only ends a wake lock
        // that something else failed to release.
        private const val LONGEST_RUN_MS = 30 * 60 * 1000L

        private fun isActive(state: RunState) =
            state is RunState.Running || state is RunState.ConfirmStart || state is RunState.ConfirmErase

        fun start(app: FastEcuApp, request: RunRequest) {
            app.requested.set(request)
            app.startForegroundService(Intent(app, RunService::class.java))
        }
    }
}
