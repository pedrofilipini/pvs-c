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
import org.pvsc.solar.data.settingPath
import org.pvsc.solar.data.parsePairAnswer
import org.pvsc.solar.data.saveRemote
import org.pvsc.solar.data.Profile
import org.pvsc.solar.data.Profiles
import org.pvsc.solar.data.OtherPvsException
import org.pvsc.solar.data.PvsConfig
import org.pvsc.solar.data.PvsClient
import org.pvsc.solar.data.Source
import org.pvsc.solar.data.discoverCollectors
import org.pvsc.solar.data.loadPvs
import org.pvsc.solar.data.saveForWidget
import org.pvsc.solar.data.savePvs
import org.pvsc.solar.data.sourceOrder
import kotlinx.coroutines.CancellationException
import org.json.JSONObject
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
 *
 * Several places ("Home", "Dad's house") can be set up, each with its own collector and pairing;
 * one is active at a time ([place], see data/Profiles.kt) and the widgets and alerts follow it.
 *
 * Without pvsapp, a place can read its PVS directly ([pvs], data/Pvs.kt): the live values only,
 * every 5 seconds while the app is on screen, never saved. [sourceOrder] says which is used.
 */
class MainViewModel(app: Application) : AndroidViewModel(app) {
    init { HomeLink.appContext = app.applicationContext }
    private val prefs = app.getSharedPreferences("pvsc", Context.MODE_PRIVATE)

    /** The places set up on this phone, and the one the app shows. */
    var places by mutableStateOf(Profiles.list(prefs))
        private set
    var place by mutableStateOf(Profiles.active(prefs))
        private set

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

    /** The day open in the day screen ("2026-12-05"). */
    var dayKey by mutableStateOf<String?>(null)
        private set
    /** That day and the ones next to it, by date, and why a day couldn't load. */
    var days by mutableStateOf<Map<String, DayDetail>>(emptyMap())
        private set
    var dayProblems by mutableStateOf<Map<String, String>>(emptyMap())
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

    /**
     * A pairing waiting for the user: [placeId] is the place it belongs to (the one using that
     * collector), or null for a new place; [name] is what the dialog suggests calling it.
     */
    data class PairOffer(val base: String, val secret: String, val placeId: String?, val name: String)

    private var directSkips = 0
    private var endpointsChecked = false
    /** The pvsapp at [address] was checked to be this place's (see [isOtherCollector]). */
    private var directChecked = false
    /** At the last check, another collector answered at [address]: the phone is somewhere else. */
    var otherCollectorHere by mutableStateOf(false)
        private set
    /** The place's PVS, for reading it without pvsapp; null if none was set up. */
    var pvs by mutableStateOf(loadPvs(prefs))
        private set
    /** The user chose the PVS although there is a pvsapp: then only the PVS is read. */
    var pvsChosen by mutableStateOf(prefs.getBoolean("pvs_chosen", false))
        private set
    /** The data on screen came from the PVS itself. */
    var direct by mutableStateOf(false)
        private set
    private var pvsClient: PvsClient? = null
    /** While the PVS stands in for pvsapp, pvsapp is tried again every twelfth time (a minute). */
    private var standInReads = 0
    private var watchJob: Job? = null

    private val sources get() = sourceOrder(address, remote != null, pvs, pvsChosen)
    /** This place has something to read. */
    val ready: Boolean get() = sources.isNotEmpty()
    /** The PVS is what this place reads, not a stand-in: live values only, no history. */
    val pvsOnly: Boolean get() = sources.firstOrNull() == Source.Pvs

    /** Counts place switches: an answer that arrives after a switch belongs to the old place. */
    private var generation = 0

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
                    if (direct) {
                        // most home networks use the same addresses: at another place, someone
                        // else's collector may answer at this one's, and then it's the tunnel
                        if (!directChecked) {
                            val own = try { HomeLink.isOwnCollector(base, r) } catch (e: Exception) { directChecked = false; throw e }
                            otherCollectorHere = !own
                            if (!own) throw IOException("another collector answers at $base")
                            directChecked = true
                        }
                        try { Client(base, connectMs = 2_500).get(path) } catch (e: IOException) { directChecked = false; throw e }
                    } else HomeLink.throughTunnel(r, path)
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
        pairError = null
        val byAddress = places.firstOrNull { Profiles.address(prefs, it.id) == base }
        val target = byAddress ?: place.takeIf { address == null }
        pairOffer = PairOffer(base, secret, target?.id, target?.name ?: "")
        if (target != null) return
        // a collector whose address changed: its key tells which place it is
        viewModelScope.launch {
            val key = runCatching { withContext(Dispatchers.IO) { parseEndpointsInfo(Client(base, connectMs = 2_500).get("/api/mobile/endpoints")) } }
                .getOrNull()?.serverPublicKey ?: return@launch
            val known = places.firstOrNull { Profiles.remote(prefs, it.id)?.serverPublicKey == key } ?: return@launch
            pairOffer?.let { o -> if (o.base == base && o.placeId == null && !pairing) pairOffer = o.copy(placeId = known.id, name = known.name) }
        }
    }

    fun dismissPair() { if (!pairing) { pairOffer = null; pairError = null } }
    fun dismissPairDone() { pairDone = null }

    /**
     * Pairs with the collector in [pairOffer], on its network as the dashboard's code is, and
     * keeps the pairing in its place (a new one if no place uses that collector), named [name].
     */
    fun pair(name: String) {
        val o = pairOffer ?: return
        if (pairing) return
        if (name.isBlank()) { pairError = "Give this place a name, such as Home."; return }
        pairing = true
        pairError = null
        viewModelScope.launch {
            try {
                val (priv, pub, mac) = withContext(Dispatchers.IO) { RemoteTunnel.newIdentity(o.secret) }
                val phone = android.os.Build.MODEL?.takeIf { it.isNotBlank() } ?: "Phone"
                val text = withContext(Dispatchers.IO) { Client(o.base).get(pairPath(pub, phone, mac)) }
                val c = withContext(Dispatchers.Default) { parsePairAnswer(text, priv, System.currentTimeMillis()) }
                if (o.placeId == null) addPlace(name) else { switchPlace(o.placeId); renamePlace(o.placeId, name) }
                if (address != o.base || pvsChosen) connect(o.base)?.let { throw IOException(it) }
                withContext(Dispatchers.IO) { stopTunnel() }
                viaInternet = false
                otherCollectorHere = false
                directChecked = true
                remote = c
                rememberPairingProblem(null)
                saveRemote(prefs, c)
                pairOffer = null
                pairDone = if (c.endpoints.isEmpty())
                    "This phone is paired, but the collector doesn't know your home's internet address yet. The dashboard's System tab, under Away from home, says what to do."
                else "Done. Away from ${place.name}, the app now reaches its collector over the internet."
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
                // a new place whose collector then didn't answer: don't leave it half set up
                if (o.placeId == null && pairOffer != null && address == null) cancelNewPlace()
            }
        }
    }

    /** Forgets this phone's pairing (the dashboard still lists it until removed there). */
    fun forgetRemote() {
        stopTunnel()
        otherCollectorHere = false
        remote = null
        rememberPairingProblem(null)
        viaInternet = false
        saveRemote(prefs, null)
    }

    override fun onCleared() { stopTunnel() }

    init {
        loadSaved()
        if (AlertNotifier.enabled(app)) Widgets.schedule(app)   // keeps the 15-minute check going
    }

    /** What the phone kept for the active place: shown at once, before the first refresh. */
    private fun loadSaved() {
        direct = false
        if (pvsOnly) {                             // nothing is kept from a PVS
            summary = null
            summaryAt = 0L
            history = null
            return
        }
        summary = prefs.getString("summary_json", null)?.let { text -> runCatching { parseSummary(text) }.getOrNull() }
        summaryAt = if (summary != null) prefs.getLong("summary_at", 0L) else 0L
        history = prefs.getString("history_json", null)?.let { text -> runCatching { parseHistory(text) }.getOrNull() }
    }

    /** Shows [id] instead of the current place: its own collector, pairing and saved data. */
    fun switchPlace(id: String) {
        if (id == place.id) return
        Profiles.switchTo(prefs, id)
        reloadPlace()
    }

    /** Adds a place with nothing set up yet and shows it: the setup screen asks for its collector. */
    fun addPlace(name: String) {
        Profiles.add(prefs, name)
        reloadPlace()
    }

    fun renamePlace(id: String, name: String) {
        Profiles.rename(prefs, id, name)
        places = Profiles.list(prefs)
        place = Profiles.active(prefs)
    }

    /** Forgets [id] on this phone; the active place switches to another one. */
    fun removePlace(id: String) {
        Profiles.remove(prefs, id)
        reloadPlace()
    }

    /** A place was just added (its setup screen is open) and the user changed their mind. */
    fun cancelNewPlace() {
        if (!ready && places.size > 1) removePlace(place.id)
    }

    private fun reloadPlace() {
        generation++
        HomeLink.stopTunnel()
        places = Profiles.list(prefs)
        place = Profiles.active(prefs)
        address = prefs.getString("address", null)
        remote = loadRemote(prefs)
        pvs = loadPvs(prefs)
        pvsChosen = prefs.getBoolean("pvs_chosen", false)
        pairingProblem = prefs.getString("pairing_problem", null)?.let { n -> PairingProblem.entries.firstOrNull { it.name == n } }
        sourceChanged()
        loadSaved()
        historyProblem = null
        refreshing = false
        viaInternet = false
        otherCollectorHere = false
        directChecked = false
        endpointsChecked = false
        directSkips = 0
        dayKey = null
        days = emptyMap()
        dayProblems = emptyMap()
        offeredAddress = null
        viewModelScope.launch { Widgets.redrawAll(getApplication()) }
        if (ready && pollJob?.isActive == true) { refreshNow(); watchForPvsapp() }
    }

    /** Another place or another source: nothing of the last one's connection stays. */
    private fun sourceChanged() {
        watchJob?.cancel()
        watchJob = null
        pvsClient = null
        standInReads = 0
        problem = null
    }

    /** Alert notifications (Settings), off by default. */
    var notifyAlerts by mutableStateOf(AlertNotifier.enabled(app))
        private set

    fun changeNotifyAlerts(on: Boolean) {
        notifyAlerts = on
        AlertNotifier.setEnabled(getApplication(), on)
    }

    /** Show everything is being changed on the collector (Settings) */
    var changingShowEverything by mutableStateOf(false)
        private set
    /** why the last change didn't work, null if it did */
    var showEverythingError by mutableStateOf<String?>(null)
        private set

    /** The same for the electricity price */
    var changingPrice by mutableStateOf(false)
        private set
    var priceError by mutableStateOf<String?>(null)
        private set

    /** Changes a setting on the collector; returns what went wrong, null if it worked. */
    private suspend fun changeSetting(r: RemoteConfig, name: String, value: String): String? = try {
        val path = withContext(Dispatchers.Default) { settingPath(r, name, value) }
        fetch(path)
        refresh()
        null
    } catch (e: ServerError) {
        e.message
    } catch (e: TooOldException) {
        "The collector's pvsapp is too old for this setting. Update pvsapp on the collector."
    } catch (e: Exception) {
        "Can't reach your collector. Try again in a moment."
    }

    /** Turns Show everything on or off on the collector: for the dashboard and every phone. */
    fun setShowEverything(on: Boolean) {
        val r = remote ?: return
        if (changingShowEverything) return
        changingShowEverything = true
        showEverythingError = null
        viewModelScope.launch {
            showEverythingError = changeSetting(r, "show_everything", if (on) "1" else "0")
            if (showEverythingError == null) Widgets.redrawAll(getApplication())
            changingShowEverything = false
        }
    }

    /** Sets the electricity price on the collector ("off", "average", "0.17" or "list"), likewise. */
    fun setElectricityPrice(value: String) {
        val r = remote ?: return
        if (changingPrice) return
        changingPrice = true
        priceError = null
        viewModelScope.launch {
            priceError = changeSetting(r, "electricity_price", value)
            changingPrice = false
            if (priceError == null) loadHistory()
        }
    }

    fun startPolling() {
        if (pollJob?.isActive == true) return
        HomeLink.screensActive = true
        pollJob = viewModelScope.launch {
            while (isActive) {
                refresh()
                delay(if (direct || pvsOnly) 5_000 else 10_000)
            }
        }
        watchForPvsapp()
    }

    fun stopPolling() {
        pollJob?.cancel()
        pollJob = null
        watchJob?.cancel()
        watchJob = null
        pvsClient = null                           // back on screen, the phone may be at another place
        standInReads = 0
        HomeLink.screensActive = false
        // the tunnel stops with the app (a widget update opens it again only for its request)
        viewModelScope.launch(Dispatchers.IO) { stopTunnel() }
        endpointsChecked = false
        directChecked = false                      // back on screen, the phone may be somewhere else
        updateWidgets()
    }

    /** Home-screen widgets show what the app just saw; from a PVS, only that is saved, and only for them. */
    private fun updateWidgets() {
        val s = summary?.takeIf { pvsOnly && it.onlyLive }
        val at = summaryAt
        val p = pvs
        viewModelScope.launch {
            if (s != null && Widgets.anyPlaced(getApplication()) && pvsOnly && pvs == p) saveForWidget(prefs, s, at)
            Widgets.redrawAll(getApplication())
        }
    }

    fun refreshNow() {
        viewModelScope.launch { refresh(); loadHistory() }
    }

    /**
     * Reads the PVS itself. Returns false when that didn't work and it is only a stand-in for
     * pvsapp: then pvsapp's problem is the one to show.
     */
    private suspend fun refreshFromPvs(p: PvsConfig, standIn: Boolean): Boolean {
        val gen = generation
        val client = pvsClient ?: PvsClient(p.host).also { pvsClient = it }
        try {
            val s = withContext(Dispatchers.IO) { client.read(p.serial) }
            if (gen != generation || pvs != p) return true
            summary = s                            // only on screen: never saved
            summaryAt = System.currentTimeMillis()
            direct = true
            viaInternet = false
            problem = null
            return true
        } catch (e: CancellationException) {
            throw e
        } catch (e: Exception) {
            if (pvsClient === client) pvsClient = null
            if (standIn) return false
            if (gen != generation || pvs != p) return true
            problem = when {
                e is OtherPvsException -> "The PVS at ${p.host} isn't ${place.name}'s: the phone may be on another network."
                !isOnline(getApplication()) -> "This phone isn't connected to a network."
                else -> "Can't read your PVS at ${p.host}. It answers only on the home Wi‑Fi."
            }
            return true
        }
    }

    /**
     * While a PVS is read only because there is no pvsapp (or it doesn't answer), a pvsapp that
     * shows up on the network takes over, if it reads the same PVS.
     */
    private fun watchForPvsapp() {
        if (watchJob?.isActive == true || pvs == null || pvsChosen || remote != null) return
        watchJob = viewModelScope.launch {
            try {
                discoverCollectors(getApplication()).collect { f ->
                    val p = pvs ?: return@collect
                    if (pvsChosen || remote != null || !(address == null || direct) || f.address == address) return@collect
                    val same = runCatching {
                        withContext(Dispatchers.IO) { JSONObject(Client(f.address).get("/api/state")).getJSONObject("pvs").optString("serial") == p.serial }
                    }.getOrDefault(false)
                    if (same && !pvsChosen && remote == null && pvs == p) connect(f.address)
                }
            } catch (e: CancellationException) { throw e } catch (e: Exception) { /* no discovery on this network */ }
        }
    }

    /**
     * Reads the PVS at [host] from now on; returns null when it worked, else the reason.
     * [chosen]: there is a pvsapp, and the user wants the PVS anyway.
     */
    suspend fun connectPvs(host: String, chosen: Boolean): String? {
        val client = PvsClient(host)
        val (p, s) = try {
            withContext(Dispatchers.IO) { client.serial().let { sn -> PvsConfig(host, sn) to client.read(sn) } }
        } catch (e: CancellationException) {
            throw e
        } catch (e: org.pvsc.solar.data.PvsAnswerException) {
            return "Something answered at $host, but ${e.message}."
        } catch (e: Exception) {
            return "No PVS answered at $host. Check the address and that this phone is on the same Wi‑Fi."
        }
        generation++                               // an answer still on its way is pvsapp's
        refreshing = false
        savePvs(prefs, p)
        prefs.edit { putBoolean("pvs_chosen", chosen); remove("widget_error"); remove("pvs_widget") }
        pvs = p
        pvsChosen = chosen
        sourceChanged()
        pvsClient = client
        history = null
        summary = s
        summaryAt = System.currentTimeMillis()
        direct = true
        viaInternet = false
        updateWidgets()
        withContext(Dispatchers.IO) { stopTunnel() }
        watchForPvsapp()
        return null
    }

    /** Back to this place's pvsapp after [connectPvs] with chosen. */
    fun usePvsapp() {
        prefs.edit { putBoolean("pvs_chosen", false); remove("widget_error"); remove("pvs_widget") }
        pvsChosen = false
        generation++
        refreshing = false
        sourceChanged()
        loadSaved()
        updateWidgets()
        refreshNow()
        watchForPvsapp()
    }

    private suspend fun refresh() {
        val order = sources
        val p = pvs
        if (order.firstOrNull() == Source.Pvs || (order.size > 1 && direct && ++standInReads % 12 != 0)) {
            refreshing = summary == null
            val done = refreshFromPvs(p!!, standIn = order.size > 1)
            refreshing = false
            if (done) return
        }
        val base = address ?: return
        val gen = generation
        refreshing = true
        try {
            val text = fetch("/api/mobile/summary")
            val s = withContext(Dispatchers.Default) { parseSummary(text) }
            if (gen != generation) return
            summary = s
            direct = false
            AlertNotifier.markSeen(getApplication(), s.alerts)   // on screen now: no notification later
            if (!endpointsChecked && remote != null) { endpointsChecked = true; checkEndpoints() }
            summaryAt = System.currentTimeMillis()
            problem = if (s.api > SUPPORTED_API) "Your collector is newer than this app. Update the app to see everything." else null
            prefs.edit { putString("summary_json", text); putLong("summary_at", summaryAt) }
        } catch (e: TooOldException) {
            if (gen != generation) return
            problem = "The collector's pvsapp is too old for this app. Update pvsapp on the collector."
        } catch (e: JSONException) {
            if (gen != generation) return
            problem = "Unexpected answer from $base. Is this the address of pvsapp?"
        } catch (e: CancellationException) {
            throw e
        } catch (e: Exception) {
            if (gen != generation) return
            if (order.size > 1 && refreshFromPvs(p!!, standIn = true)) return
            if (direct) loadSaved()                // the stand-in stopped too: pvsapp's last data
            problem = when {
                !isOnline(getApplication()) -> "This phone has no internet connection: Wi-Fi is off or not connected, and there's no mobile data."
                remote == null -> "Can't reach your collector at ${base.removePrefix("http://")}."
                otherCollectorHere ->
                    "Can't reach ${place.name}'s collector over the internet, and the one on this network is a different one."
                pairingProblem == PairingProblem.RemoteOff ->
                    "Can't reach your collector: it has away from home turned off. See Settings."
                else -> "Can't reach your collector, at home or over the internet."
            }
        } finally {
            if (gen == generation) refreshing = false
        }
    }

    fun loadHistory() {
        if (address == null || pvsOnly) return
        val gen = generation
        viewModelScope.launch {
            try {
                val text = fetch("/api/energy/monthly")
                val h = withContext(Dispatchers.Default) { parseHistory(text) }
                if (gen != generation) return@launch
                history = h
                historyProblem = null
                prefs.edit { putString("history_json", text) }
            } catch (e: Exception) {
                if (gen == generation) historyProblem = "Can't load the history right now."
            }
        }
    }


    /** A link asked to connect to [base]: the setup screen shows it for the user to confirm. */
    fun offer(base: String) { offeredAddress = base }
    fun clearOffer() { offeredAddress = null }

    /** Every day the day screen can show, oldest first: the ones with data, and the open one. */
    fun dayKeys(): List<String> {
        val withData = history?.days.orEmpty().filter { it.solarKwh != null || it.homeKwh != null }.map { it.key }
        return (withData + listOfNotNull(dayKey)).distinct().sorted()
    }

    /** Opens [key], and gets the days next to it ready for sliding to them. */
    fun openDay(key: String) {
        dayKey = key
        val all = dayKeys()
        val at = all.indexOf(key)
        val near = all.subList((at - 2).coerceAtLeast(0), (at + 3).coerceAtMost(all.size))
        days = days.filterKeys { it in near }
        dayProblems = dayProblems.filterKeys { it in near }
        loadDay(key)
        listOfNotNull(all.getOrNull(at - 1), all.getOrNull(at + 1)).filter { it !in days }.forEach { loadDay(it) }
    }

    private fun loadDay(key: String) {
        dayProblems = dayProblems - key
        if (address == null) return
        val gen = generation
        viewModelScope.launch {
            try {
                val text = fetch("/api/mobile/day?date=$key")
                val d = withContext(Dispatchers.Default) { parseDay(text) }
                if (gen == generation) days = days + (key to d)
            } catch (e: TooOldException) {
                if (gen == generation) dayProblems = dayProblems + (key to "The collector's pvsapp is too old to show single days. Update pvsapp on the collector.")
            } catch (e: Exception) {
                if (gen == generation) dayProblems = dayProblems + (key to "Can't load this day right now.")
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
            directChecked = false
            history = null
            prefs.edit { remove("history_json") }
        }
        if (direct || pvsOnly) { generation++; refreshing = false }   // an answer still on its way is the PVS's
        address = base
        pvsChosen = false                          // the user picked pvsapp, or it took over by itself
        direct = false
        sourceChanged()
        offeredAddress = null
        summary = s
        summaryAt = System.currentTimeMillis()
        problem = null
        prefs.edit { putBoolean("pvs_chosen", false); remove("pvs_widget"); remove("widget_error"); putString("address", base); putString("summary_json", text); putLong("summary_at", summaryAt) }
        loadHistory()
        viewModelScope.launch { Widgets.redrawAll(getApplication()) }
        return null
    }
}
