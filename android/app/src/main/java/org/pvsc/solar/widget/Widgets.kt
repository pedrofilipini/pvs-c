package org.pvsc.solar.widget

import android.content.Context
import androidx.core.content.edit
import androidx.glance.GlanceId
import androidx.glance.action.ActionParameters
import androidx.glance.appwidget.GlanceAppWidgetManager
import androidx.glance.appwidget.action.ActionCallback
import androidx.glance.appwidget.state.updateAppWidgetState
import androidx.work.Constraints
import androidx.work.ExistingPeriodicWorkPolicy
import androidx.work.ExistingWorkPolicy
import androidx.work.NetworkType
import androidx.work.OneTimeWorkRequestBuilder
import androidx.work.PeriodicWorkRequestBuilder
import androidx.work.WorkManager
import java.util.concurrent.TimeUnit

/**
 * The home-screen widgets: "Solar now" (2x1, [SmallWidget]) and "Solar today" (3x2 with the
 * curve, [CurveWidget]). Both show the last summary saved on the phone (the app saves it too)
 * and are refreshed by [RefreshWorker]: every 15 minutes while a widget is on the home screen
 * (Android may wait longer when the phone is idle), and when ⟳ is tapped.
 */
object Widgets {
    private const val PERIODIC = "widget-refresh"
    private const val NOW = "widget-refresh-now"
    const val PREFS = "pvsc"

    private val online = Constraints.Builder().setRequiredNetworkType(NetworkType.CONNECTED).build()

    /** Starts the 15-minute refresh (kept if already scheduled). */
    fun schedule(ctx: Context) {
        WorkManager.getInstance(ctx).enqueueUniquePeriodicWork(
            PERIODIC, ExistingPeriodicWorkPolicy.KEEP,
            PeriodicWorkRequestBuilder<RefreshWorker>(15, TimeUnit.MINUTES).setConstraints(online).build(),
        )
    }

    fun unschedule(ctx: Context) {
        WorkManager.getInstance(ctx).cancelUniqueWork(PERIODIC)
    }

    /** Refresh right away (the ⟳ button, or a widget just placed): shows "Updating…" until done. */
    suspend fun refreshNow(ctx: Context) {
        ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit {
            putBoolean("widget_refreshing", true)
            putLong("widget_refreshing_at", System.currentTimeMillis())
        }
        redrawAll(ctx)
        enqueueNow(ctx)
    }

    /** One update as soon as possible; it redraws the widgets when done. */
    fun enqueueNow(ctx: Context) {
        // no network constraint: offline, it fails at once and says so instead of "Updating…" forever
        WorkManager.getInstance(ctx).enqueueUniqueWork(
            NOW, ExistingWorkPolicy.KEEP, OneTimeWorkRequestBuilder<RefreshWorker>().build(),
        )
    }

    /** Redraws every placed widget from what is saved on the phone (no network). */
    suspend fun redrawAll(ctx: Context) {
        val m = GlanceAppWidgetManager(ctx)
        val stamp = System.nanoTime()
        for (w in listOf(SmallWidget(), CurveWidget())) {
            for (id in runCatching { m.getGlanceIds(w.javaClass) }.getOrDefault(emptyList())) {
                runCatching {
                    // a new stamp in the widget's state makes a widget already on screen read the data again
                    updateAppWidgetState(ctx, id) { it[REDRAW] = stamp }
                    w.update(ctx, id)
                }
            }
        }
    }

    suspend fun anyPlaced(ctx: Context): Boolean {
        val m = GlanceAppWidgetManager(ctx)
        return m.getGlanceIds(SmallWidget::class.java).isNotEmpty() || m.getGlanceIds(CurveWidget::class.java).isNotEmpty()
    }
}

/** The ⟳ button on a widget. */
class RefreshAction : ActionCallback {
    override suspend fun onAction(context: Context, glanceId: GlanceId, parameters: ActionParameters) {
        Widgets.schedule(context)
        Widgets.refreshNow(context)
    }
}
