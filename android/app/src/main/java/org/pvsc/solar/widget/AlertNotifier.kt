package org.pvsc.solar.widget

import android.Manifest
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.os.Build
import androidx.core.app.NotificationCompat
import androidx.core.app.NotificationManagerCompat
import androidx.core.content.ContextCompat
import androidx.core.content.edit
import org.pvsc.solar.MainActivity
import org.pvsc.solar.R
import org.pvsc.solar.data.Alert
import org.pvsc.solar.data.parseSummary

/**
 * Notifications about the collector's alerts (PVS offline, panels silent, no production), off
 * until turned on in Settings. [RefreshWorker] checks every 15 minutes (Android may wait longer
 * when the phone is idle) and notifies only about an alert that wasn't there at the last check
 * or while the app was open: one that stays doesn't notify again, one that clears and comes
 * back does. Only "critical" and "warning" alerts notify.
 */
object AlertNotifier {
    private const val CHANNEL = "alerts"
    private const val ON = "notify_alerts"
    private const val SEEN = "alerts_seen"

    fun enabled(ctx: Context): Boolean = prefs(ctx).getBoolean(ON, false)

    /** Android 13+ needs the user's permission to show notifications. */
    fun permitted(ctx: Context): Boolean =
        Build.VERSION.SDK_INT < 33 ||
            ContextCompat.checkSelfPermission(ctx, Manifest.permission.POST_NOTIFICATIONS) == PackageManager.PERMISSION_GRANTED

    /** Turns notifications on or off. On: what the last summary shows counts as already seen. */
    fun setEnabled(ctx: Context, on: Boolean) {
        val p = prefs(ctx)
        val current = p.getString("summary_json", null)
            ?.let { runCatching { parseSummary(it).alerts }.getOrNull() } ?: emptyList()
        p.edit {
            putBoolean(ON, on)
            putStringSet(SEEN, keys(current))
        }
        if (on) Widgets.schedule(ctx)
    }

    /** The app showed these alerts on screen: nothing to notify about them later. */
    fun markSeen(ctx: Context, alerts: List<Alert>) {
        if (enabled(ctx)) prefs(ctx).edit { putStringSet(SEEN, keys(alerts)) }
    }

    /** After a background refresh: notify about alerts that are new since the last check. */
    fun check(ctx: Context, alerts: List<Alert>) {
        if (!enabled(ctx)) return
        val p = prefs(ctx)
        val seen = p.getStringSet(SEEN, emptySet()) ?: emptySet()
        val now = keys(alerts)
        p.edit { putStringSet(SEEN, now) }
        if (!permitted(ctx)) return
        val fresh = alerts.filter { key(it) in now && key(it) !in seen }
        if (fresh.isEmpty()) return
        ensureChannel(ctx)
        val open = PendingIntent.getActivity(
            ctx, 0, Intent(ctx, MainActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_CLEAR_TOP),
            PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT,
        )
        val nm = NotificationManagerCompat.from(ctx)
        for (a in fresh) {
            val n = NotificationCompat.Builder(ctx, CHANNEL)
                .setSmallIcon(R.drawable.ic_notify)
                .setContentTitle(a.title)
                .setContentText(a.detail)
                .setStyle(NotificationCompat.BigTextStyle().bigText(a.detail))
                .setPriority(if (a.level == "critical") NotificationCompat.PRIORITY_HIGH else NotificationCompat.PRIORITY_DEFAULT)
                .setContentIntent(open)
                .setAutoCancel(true)
                .build()
            try {
                nm.notify(a.code.hashCode(), n)       // one per kind: a repeat replaces it
            } catch (_: SecurityException) {
            }
        }
    }

    private fun ensureChannel(ctx: Context) {
        val nm = ctx.getSystemService(NotificationManager::class.java)
        if (nm.getNotificationChannel(CHANNEL) == null)
            nm.createNotificationChannel(
                NotificationChannel(CHANNEL, "Problems with the solar system", NotificationManager.IMPORTANCE_DEFAULT).apply {
                    description = "The PVS stopped answering, panels stopped reporting, or no production during the day"
                },
            )
    }

    private fun key(a: Alert) = a.code.ifEmpty { a.title }
    private fun keys(alerts: List<Alert>) =
        alerts.filter { it.level == "critical" || it.level == "warning" }.map(::key).toSet()

    private fun prefs(ctx: Context) = ctx.getSharedPreferences(Widgets.PREFS, Context.MODE_PRIVATE)
}
