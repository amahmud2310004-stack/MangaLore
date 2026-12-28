package com.mangalore.app

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.os.Build
import android.os.IBinder
import android.os.PowerManager
import androidx.core.app.NotificationCompat
import androidx.media.app.NotificationCompat as MediaNotificationCompat

/**
 * Foreground Media Playback Service: keeps MangaLore's voiced audio drama playing smoothly
 * when the screen dims or turns off, and shows Play/Pause + Prev/Next controls in the notification shade.
 */
class PlaybackService : Service() {

    companion object {
        const val CHANNEL_ID = "mangalore_playback"
        const val NOTIF_ID = 2001

        const val ACTION_UPDATE = "com.mangalore.app.PLAYBACK_UPDATE"
        const val ACTION_STOP = "com.mangalore.app.PLAYBACK_STOP"
        const val ACTION_TOGGLE = "com.mangalore.app.MEDIA_TOGGLE"
        const val ACTION_PREV = "com.mangalore.app.MEDIA_PREV"
        const val ACTION_NEXT = "com.mangalore.app.MEDIA_NEXT"

        const val EXTRA_PLAYING = "playing"
        const val EXTRA_TITLE = "title"
        const val EXTRA_SPEAKER = "speaker"
        const val EXTRA_LINE = "line"

        const val BROADCAST_CONTROL = "com.mangalore.app.CONTROL_EVENT"
        const val EXTRA_CMD = "cmd"

        fun update(context: Context, playing: Boolean, title: String, speaker: String, line: String) {
            val intent = Intent(context, PlaybackService::class.java).apply {
                action = if (playing) ACTION_UPDATE else ACTION_STOP
                putExtra(EXTRA_PLAYING, playing)
                putExtra(EXTRA_TITLE, title)
                putExtra(EXTRA_SPEAKER, speaker)
                putExtra(EXTRA_LINE, line)
            }
            try {
                if (playing) {
                    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
                        context.startForegroundService(intent)
                    } else {
                        context.startService(intent)
                    }
                } else {
                    context.startService(intent)
                }
            } catch (_: Throwable) {}
        }
    }

    private var wakeLock: PowerManager.WakeLock? = null

    override fun onCreate() {
        super.onCreate()
        ensureChannel()
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        when (intent?.action) {
            ACTION_TOGGLE -> sendControl("toggle")
            ACTION_PREV -> sendControl("prev")
            ACTION_NEXT -> sendControl("next")
            ACTION_STOP -> {
                releaseWakeLock()
                stopForeground(STOP_FOREGROUND_REMOVE)
                stopSelf()
                return START_NOT_STICKY
            }
            ACTION_UPDATE -> {
                val playing = intent.getBooleanExtra(EXTRA_PLAYING, true)
                val title = intent.getStringExtra(EXTRA_TITLE).orEmpty().ifBlank { "MangaLore Audio Drama" }
                val speaker = intent.getStringExtra(EXTRA_SPEAKER).orEmpty()
                val line = intent.getStringExtra(EXTRA_LINE).orEmpty()
                if (playing) acquireWakeLock() else releaseWakeLock()
                val notif = buildNotification(playing, title, speaker, line)
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
                    startForeground(NOTIF_ID, notif, ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PLAYBACK)
                } else {
                    startForeground(NOTIF_ID, notif)
                }
            }
        }
        return START_NOT_STICKY
    }

    private fun sendControl(cmd: String) {
        val b = Intent(BROADCAST_CONTROL).apply {
            setPackage(packageName)
            putExtra(EXTRA_CMD, cmd)
        }
        sendBroadcast(b)
    }

    private fun ensureChannel() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            val nm = getSystemService(NotificationManager::class.java)
            if (nm.getNotificationChannel(CHANNEL_ID) == null) {
                val ch = NotificationChannel(
                    CHANNEL_ID,
                    "Manga Audio Drama Playback",
                    NotificationManager.IMPORTANCE_LOW
                ).apply {
                    description = "Active voice reader playback controls"
                    setShowBadge(false)
                }
                nm.createNotificationChannel(ch)
            }
        }
    }

    private fun serviceAction(action: String, reqCode: Int): PendingIntent {
        val i = Intent(this, PlaybackService::class.java).apply { this.action = action }
        return PendingIntent.getService(
            this,
            reqCode,
            i,
            PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE
        )
    }

    private fun buildNotification(playing: Boolean, title: String, speaker: String, line: String): Notification {
        val openApp = PendingIntent.getActivity(
            this,
            0,
            Intent(this, MainActivity::class.java).apply {
                flags = Intent.FLAG_ACTIVITY_SINGLE_TOP or Intent.FLAG_ACTIVITY_CLEAR_TOP
            },
            PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE
        )
        val contentTitle = if (speaker.isNotBlank()) "$speaker · $title" else title
        val contentText = line.ifBlank { "Voicing manga panels…" }

        return NotificationCompat.Builder(this, CHANNEL_ID)
            .setSmallIcon(android.R.drawable.ic_media_play)
            .setContentTitle(contentTitle)
            .setContentText(contentText)
            .setContentIntent(openApp)
            .setOngoing(playing)
            .setOnlyAlertOnce(true)
            .setVisibility(NotificationCompat.VISIBILITY_PUBLIC)
            .addAction(android.R.drawable.ic_media_previous, "Prev", serviceAction(ACTION_PREV, 1))
            .addAction(
                if (playing) android.R.drawable.ic_media_pause else android.R.drawable.ic_media_play,
                if (playing) "Pause" else "Play",
                serviceAction(ACTION_TOGGLE, 2)
            )
            .addAction(android.R.drawable.ic_media_next, "Next", serviceAction(ACTION_NEXT, 3))
            .setStyle(MediaNotificationCompat.MediaStyle().setShowActionsInCompactView(0, 1, 2))
            .build()
    }

    private fun acquireWakeLock() {
        try {
            if (wakeLock == null) {
                val pm = getSystemService(POWER_SERVICE) as PowerManager
                wakeLock = pm.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "MangaLore::AudioDrama")
            }
            if (wakeLock?.isHeld == false) {
                wakeLock?.acquire(60 * 60 * 1000L) // 1 hour safety cap
            }
        } catch (_: Throwable) {}
    }

    private fun releaseWakeLock() {
        try {
            if (wakeLock?.isHeld == true) wakeLock?.release()
        } catch (_: Throwable) {}
    }

    override fun onDestroy() {
        releaseWakeLock()
        super.onDestroy()
    }

    override fun onBind(intent: Intent?): IBinder? = null
}
