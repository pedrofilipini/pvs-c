package org.pvsc.solar

import android.app.Application
import android.content.Context
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.core.content.edit
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import org.pvsc.solar.data.Client
import org.pvsc.solar.data.DayDetail
import org.pvsc.solar.data.History
import org.pvsc.solar.data.SUPPORTED_API
import org.pvsc.solar.data.Summary
import org.pvsc.solar.data.TooOldException
import org.pvsc.solar.data.parseDay
import org.pvsc.solar.data.parseHistory
import org.pvsc.solar.ui.ThemeMode
import org.pvsc.solar.data.parseSummary
import org.pvsc.solar.data.RemoteConfig
import org.pvsc.solar.data.HomeLink
import org.pvsc.solar.data.RemoteTunnel
import org.pvsc.solar.widget.Widgets
import org.pvsc.solar.widget.AlertNotifier
import org.pvsc.solar.data.ServerError
import org.pvsc.solar.data.isOnline
import org.pvsc.solar.data.loadRemote
import org.pvsc.solar.data.pairPath
import org.pvsc.solar.data.PairingProblem
import org.pvsc.solar.data.pairingProblem
import org.pvsc.solar.data.parseEndpointsInfo
import org.pvsc.solar.data.endpointsPath
import org.pvsc.solar.data.parsePairAnswer
import org.pvsc.solar.data.saveRemote
import java.io.IOException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.json.JSONException

/**
 * Holds the collector's address and the last data. The summary refreshes every 10 seconds
 * while the app is on screen (startPolling / stopPolling follow the activity's start/stop);
 * nothing runs in the background. The last good summary is kept on the phone, so the app
 * opens with data even when the collector can't be reached.
 *
 * With remote access set up ([remote]), every request first tries the home address and, when
 * that doesn't answer, goes through the WireGuard tunnel to home ([fetch]). The tunnel runs
 * only while the app is on screen.
 */
class MainViewModel(app: Application) : AndroidViewModel(app) {
    init { HomeLink.appContext = app.applicationContext }
    private val prefs = app.getSharedPreferences("pvsc", Context.MODE_PRIVATE)

    var address by mutableStateOf(prefs.getString("address", null))
        private set
    var summary by mutableStateOf<Summary?>(null)
        private set
    /** Phone time (ms) when [summary] was received. */
    var summaryAt by mutableLongStateOf(0L)
        private set
    /** Why the last refresh failed; null when it worked. */
    var problem by mutableStateOf<String?>(null)
        private set
    var refreshing by mutableStateOf(false)
        private set
    var history by mutableStateOf<History?>(null)
        private set
    var historyProblem by mutableStateOf<String?>(null)
        private set

    /** Light, night or as the phone is set (Settings). */
    var themeMode by mutableStateOf(runCatching { ThemeMode.valueOf(prefs.getString("theme", "System")!!) }.getOrDefault(ThemeMode.System))
        private set

    fun setTheme(m: ThemeMode) {
        themeMode = m
        prefs.edit { putString("theme", m.name) }
    }

    /** An address from a pvsc://connect link (the dashboard's QR code), waiting for the user to confirm. */
    var offeredAddress by mutableStateOf<String?>(null)
        private set

    /** The day open in the day screen ("2026-12-05"), its data, and why it couldn't load. */
    var dayKey by mutableStateOf<String?>(null)
        private set
    var day by mutableStateOf<DayDetail?>(null)
        private set
    var dayProblem by mutableStateOf<String?>(null)
        private set

    private var pollJob: Job? = null

    /** Remote access: this phone's pairing with home, null if not set up. */
    var remote by mutableStateOf(loadRemote(prefs))
        private set
    /**
     * Why [remote] won't work with the collector at [address], as last seen from it (kept, so
     * the app can say why while away from home); null when fine or not known.
     */
    var pairingProblem by mutableStateOf(
        prefs.getString("pairing_problem", null)?.let { n -> PairingProblem.entries.firstOrNull { it.name == n } })
        private set

    private fun rememberPairingProblem(p: PairingProblem?) {
        pairingProblem = p
        prefs.edit { if (p == null) remove("pairing_problem") else putString("pairing_problem", p.name) }
    }

    /** The last data came through the internet (the tunnel), not the home network. */
    var viaInternet by mutableStateOf(false)
        private set
    /** A pairing code from the dashboard (pvsc://pair link), waiting for the user to confirm. */
    var pairOffer by mutableStateOf<PairOffer?>(null)
        private set
    var pairing by mutableStateOf(false)
        private set
    /** Why pairing failed, shown in the pairing dialog. */
    var pairError by mutableStateOf<String?>(null)
        private set
    /** Shown once after pairing worked. */
    var pairDone by mutableStateOf<String?>(null)
        private set

    data class PairOffer(val base: String, val secret: String)

    private var directSkips = 0
    private var endpointsChecked = false

    /**
     * GET [path] from the collector: on the home network, or through the tunnel when the home
     * address doesn't answer and remote access is set up. While away, the home address is
     * tried again about once a minute (every sixth request), so the app switches back by itself.
     */
    private suspend fun fetch(path: String): String {
        val base = address ?: throw IOException("no collector set")
        val r = remote ?: return withContext(Dispatchers.IO) { Client(base).get(path) }
        val directFirst = !viaInternet || ++directSkips >= 6
        if (directFirst) directSkips = 0
        var last: Exception? = null
        for (direct in if (directFirst) listOf(true, false) else listOf(false, true)) {
            try {
                val text = withContext(Dispatchers.IO) {
                    if (direct) Client(base, connectMs = 2_500).get(path) else HomeLink.throughTunnel(r, path)
                }
                if (direct && viaInternet) withContext(Dispatchers.IO) { HomeLink.stopTunnel() }
                viaInternet = !direct
                return text
            } catch (e: ServerError) { throw e } catch (e: TooOldException) { throw e } catch (e: Exception) { last = e }
        }
        throw last!!
    }

    private fun stopTunnel() = HomeLink.stopTunnel()

    /**
     * Home's public address may change: pvsapp tells the current one, also through the tunnel.
     * Its answer also shows whether this phone's pairing is with this collector at all.
     */
    private suspend fun checkEndpoints() {
        val r = remote ?: return
        val info = runCatching { parseEndpointsInfo(fetch(endpointsPath(r))) }.getOrNull() ?: return
        if (remote != r) return
        val p = pairingProblem(r, info)
        if (p != pairingProblem) rememberPairingProblem(p)
        if (p != null) return                     // its addresses belong to another collector
        val eps = info.endpoints
        if (eps.isNotEmpty() && eps != r.endpoints) {
            remote = r.copy(endpoints = eps)
            saveRemote(prefs, remote)
        }
    }

    /** A pvsc://pair link: ask the user before pairing. */
    fun offerPair(base: String, secret: String) {
        pairOffer = PairOffer(base, secret)
        pairError = null
    }

    fun dismissPair() { if (!pairing) { pairOffer = null; pairError = null } }
    fun dismissPairDone() { pairDone = null }

    /** Pairs with the collector in [pairOffer]: on the home network, as the dashboard's code is. */
    fun pair() {
        val o = pairOffer ?: return
        if (pairing) return
        pairing = true
        pairError = null
        viewModelScope.launch {
            try {
                val (priv, pub, mac) = withContext(Dispatchers.IO) { RemoteTunnel.newIdentity(o.secret) }
                val name = android.os.Build.MODEL?.takeIf { it.isNotBlank() } ?: "Phone"
                val text = withContext(Dispatchers.IO) { Client(o.base).get(pairPath(pub, name, mac)) }
                val c = withContext(Dispatchers.Default) { parsePairAnswer(text, priv, System.currentTimeMillis()) }
                if (address != o.base) connect(o.base)?.let { throw IOException(it) }
                withContext(Dispatchers.IO) { stopTunnel() }
                viaInternet = false
                remote = c
                rememberPairingProblem(null)
                saveRemote(prefs, c)
                pairOffer = null
                pairDone = if (c.endpoints.isEmpty())
                    "This phone is paired, but the collector doesn't know your home's internet address yet. The dashboard's System tab, under Away from home, says what to do."
                else "Done. Away from home, the app now reaches your collector over the internet."
            } catch (e: ServerError) {
                pairError = e.message
            } catch (e: TooOldException) {
                pairError = "The collector's pvsapp doesn't have remote access yet. Update pvsapp on the collector."
            } catch (e: UnsatisfiedLinkError) {
                pairError = "Remote access doesn't work on this phone (its processor type isn't supported)."
            } catch (e: Exception) {
                pairError = "Couldn't reach the collector at ${o.base.removePrefix("http://")}. Pairing works only on the home Wi‑Fi."
            } finally {
                pairing = false
            }
        }
    }

    /** Forgets this phone's pairing (the dashboard still lists it until removed there). */
    fun forgetRemote() {
        stopTunnel()
        remote = null
        rememberPairingProblem(null)
        viaInternet = false
        saveRemote(prefs, null)
    }

    override fun onCleared() { stopTunnel() }

    init {
        prefs.getString("summary_json", null)?.let { text ->
            runCatching { parseSummary(text) }.getOrNull()?.let {
                summary = it
                summaryAt = prefs.getLong("summary_at", 0L)
            }
        }
        prefs.getString("history_json", null)?.let { text -> history = runCatching { parseHistory(text) }.getOrNull() }
        if (AlertNotifier.enabled(app)) Widgets.schedule(app)   // keeps the 15-minute check going
    }

    /** Alert notifications (Settings), off by default. */
    var notifyAlerts by mutableStateOf(AlertNotifier.enabled(app))
        private set

    fun changeNotifyAlerts(on: Boolean) {
        notifyAlerts = on
        AlertNotifier.setEnabled(getApplication(), on)
    }

    fun startPolling() {
        if (pollJob?.isActive == true) return
        HomeLink.screensActive = true
        pollJob = viewModelScope.launch {
            while (isActive) {
                refresh()
                delay(10_000)
            }
        }
    }

    fun stopPolling() {
        pollJob?.cancel()
        pollJob = null
        HomeLink.screensActive = false
        // the tunnel stops with the app (a widget update opens it again only for its request)
        viewModelScope.launch(Dispatchers.IO) { stopTunnel() }
        endpointsChecked = false
        // home-screen widgets show what the app just saw
        viewModelScope.launch { Widgets.redrawAll(getApplication()) }
    }

    fun refreshNow() {
        viewModelScope.launch { refresh(); loadHistory() }
    }

    private suspend fun refresh() {
        val base = address ?: return
        refreshing = true
        try {
            val text = fetch("/api/mobile/summary")
            val s = withContext(Dispatchers.Default) { parseSummary(text) }
            summary = s
            AlertNotifier.markSeen(getApplication(), s.alerts)   // on screen now: no notification later
            if (!endpointsChecked && remote != null) { endpointsChecked = true; checkEndpoints() }
            summaryAt = System.currentTimeMillis()
            problem = if (s.api > SUPPORTED_API) "Your collector is newer than this app. Update the app to see everything." else null
            prefs.edit { putString("summary_json", text); putLong("summary_at", summaryAt) }
        } catch (e: TooOldException) {
            problem = "The collector's pvsapp is too old for this app. Update pvsapp on the collector."
        } catch (e: JSONException) {
            problem = "Unexpected answer from $base. Is this the address of pvsapp?"
        } catch (e: Exception) {
            problem = when {
                !isOnline(getApplication()) -> "This phone has no internet connection: Wi-Fi is off or not connected, and there's no mobile data."
                remote == null -> "Can't reach your collector at ${base.removePrefix("http://")}."
                pairingProblem == PairingProblem.OtherCollector ->
                    "Can't reach your collector: this phone is paired with a different one for away from home. See Settings."
                pairingProblem == PairingProblem.RemoteOff ->
                    "Can't reach your collector: it has away from home turned off. See Settings."
                else -> "Can't reach your collector, at home or over the internet."
            }
        } finally {
            refreshing = false
        }
    }

    fun loadHistory() {
        if (address == null) return
        viewModelScope.launch {
            try {
                val text = fetch("/api/energy/monthly")
                history = withContext(Dispatchers.Default) { parseHistory(text) }
                historyProblem = null
                prefs.edit { putString("history_json", text) }
            } catch (e: Exception) {
                historyProblem = "Can't load the history right now."
            }
        }
    }


    /** A link asked to connect to [base]: the setup screen shows it for the user to confirm. */
    fun offer(base: String) { offeredAddress = base }
    fun clearOffer() { offeredAddress = null }

    fun openDay(key: String) {
        dayKey = key
        if (day?.date != key) day = null
        dayProblem = null
        if (address == null) return
        viewModelScope.launch {
            try {
                val text = fetch("/api/mobile/day?date=$key")
                val d = withContext(Dispatchers.Default) { parseDay(text) }
                if (dayKey == key) day = d
            } catch (e: TooOldException) {
                if (dayKey == key) dayProblem = "The collector's pvsapp is too old to show single days. Update pvsapp on the collector."
            } catch (e: Exception) {
                if (dayKey == key) dayProblem = "Can't load this day right now."
            }
        }
    }

    fun closeDay() { dayKey = null }

    /** Tries [base]; on success saves it as the collector's address and returns null, else the reason. */
    suspend fun connect(base: String): String? {
        val text = try {
            withContext(Dispatchers.IO) { Client(base).get("/api/mobile/summary") }
        } catch (e: TooOldException) {
            return "pvsapp answered, but it's too old for this app. Update pvsapp on that computer first."
        } catch (e: Exception) {
            return "Nothing answered at ${base.removePrefix("http://")}. Check the address and that this phone is on the same network."
        }
        val s = try {
            parseSummary(text)
        } catch (e: JSONException) {
            return "Something answered at that address, but it isn't pvsapp."
        }
        if (base != address) {
            endpointsChecked = false              // check the pairing against this collector
            history = null
            prefs.edit { remove("history_json") }
        }
        address = base
        offeredAddress = null
        summary = s
        summaryAt = System.currentTimeMillis()
        problem = null
        prefs.edit { putString("address", base); putString("summary_json", text); putLong("summary_at", summaryAt) }
        loadHistory()
        viewModelScope.launch { Widgets.redrawAll(getApplication()) }
        return null
    }
}
