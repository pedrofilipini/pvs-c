package org.pvsc.solar.widget

import android.content.Context
import androidx.core.content.edit
import androidx.work.CoroutineWorker
import androidx.work.WorkerParameters
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import org.json.JSONException
import org.pvsc.solar.data.HomeLink
import org.pvsc.solar.data.Profiles
import org.pvsc.solar.data.PvsClient
import org.pvsc.solar.data.pvsOnly
import org.pvsc.solar.data.saveForWidget
import org.pvsc.solar.data.TooOldException
import org.pvsc.solar.data.isOnline
import org.pvsc.solar.data.loadRemote
import org.pvsc.solar.data.parseSummary

/**
 * One widget update: fetch the summary (home address first, then the tunnel when away from home
 * and remote access is set up), save it where the app keeps it, redraw the widgets. When the
 * app isn't open, the tunnel is closed again right after: nothing stays connected between
 * updates. With alert notifications on (Settings), it also runs without widgets: [AlertNotifier].
 * About 3 KB on the home network, about 10 KB through the tunnel.
 *
 * A place that reads its PVS without pvsapp gets one reading of the PVS instead; notifications
 * still come from its pvsapp, when it has one.
 */
class RefreshWorker(ctx: Context, params: WorkerParameters) : CoroutineWorker(ctx, params) {
    override suspend fun doWork(): Result {
        HomeLink.appContext = applicationContext
        val ctx = applicationContext
        if (!Widgets.anyPlaced(ctx) && !AlertNotifier.enabled(ctx)) {
            Widgets.unschedule(ctx)
            return Result.success()
        }
        val prefs = ctx.getSharedPreferences(Widgets.PREFS, Context.MODE_PRIVATE)
        val base = prefs.getString("address", null)
        val place = Profiles.activeId(prefs)
        val pvs = pvsOnly(prefs)
        // the source or the place may change meanwhile: then this answer is about the old one
        fun same() = Profiles.activeId(prefs) == place && pvsOnly(prefs) == pvs
        if (pvs != null && Widgets.anyPlaced(ctx)) {
            val s = runCatching { withContext(Dispatchers.IO) { PvsClient(pvs.host).read(pvs.serial) } }.getOrNull()
            if (same()) {
                if (s != null) saveForWidget(prefs, s, System.currentTimeMillis())
                else prefs.edit { putString("widget_error", if (isOnline(ctx)) "Can't reach" else "No internet") }
            }
        }
        try {
            if (base != null && (pvs == null || AlertNotifier.enabled(ctx))) {
                val remote = loadRemote(prefs)
                val (text, viaInternet) = withContext(Dispatchers.IO) { HomeLink.getOnce(base, remote, "/api/mobile/summary") }
                val s = parseSummary(text)   // only save an answer the widgets can show
                // widgets and alerts follow the active place: if the user switched meanwhile, this answer is the old place's
                if (!same()) return Result.success()
                AlertNotifier.check(ctx, s.alerts)
                prefs.edit {
                    putString("summary_json", text)
                    putLong("summary_at", System.currentTimeMillis())
                    putBoolean("widget_via_internet", viaInternet)
                    if (pvs == null) remove("widget_error")
                }
            }
        } catch (e: TooOldException) {
            if (same() && pvs == null) prefs.edit { putString("widget_error", "Update pvsapp") }
        } catch (e: JSONException) {
            if (same() && pvs == null) prefs.edit { putString("widget_error", "Not pvsapp") }
        } catch (e: Exception) {
            if (same() && pvs == null) prefs.edit { putString("widget_error", if (isOnline(ctx)) "Can't reach" else "No internet") }
        } finally {
            if (!HomeLink.screensActive) withContext(Dispatchers.IO) { HomeLink.stopTunnel() }
            prefs.edit { putBoolean("widget_refreshing", false) }
            Widgets.redrawAll(ctx)
        }
        return Result.success()
    }
}
