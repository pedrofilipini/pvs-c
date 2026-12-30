package org.pvsc.solar

import android.content.Intent
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.BackHandler
import androidx.activity.compose.setContent
import androidx.activity.SystemBarStyle
import androidx.activity.enableEdgeToEdge
import androidx.activity.viewModels
import androidx.compose.foundation.background
import androidx.compose.foundation.isSystemInDarkTheme
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.DateRange
import androidx.compose.material.icons.filled.Home
import androidx.compose.material.icons.filled.Settings
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material.icons.filled.Add
import androidx.compose.material.icons.filled.ArrowDropDown
import androidx.compose.material.icons.filled.Check
import androidx.compose.foundation.clickable
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.ui.text.input.KeyboardCapitalization
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.TextButton
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.NavigationBar
import androidx.compose.material3.NavigationBarItem
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Text
import androidx.compose.material3.TopAppBar
import androidx.compose.material3.TopAppBarDefaults
import androidx.compose.material3.pulltorefresh.PullToRefreshBox
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.saveable.rememberSaveableStateHolder
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.graphics.vector.path
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.LifecycleStartEffect
import androidx.lifecycle.viewmodel.compose.viewModel
import org.pvsc.solar.data.Sources
import org.pvsc.solar.data.Found
import org.pvsc.solar.data.discoverCollectors
import org.pvsc.solar.data.findPvs
import org.pvsc.solar.data.normalizeAddress
import org.pvsc.solar.ui.DayScreen
import org.pvsc.solar.ui.HistoryScreen
import org.pvsc.solar.ui.NoHistoryScreen
import org.pvsc.solar.ui.NowScreen
import org.pvsc.solar.ui.Pal
import org.pvsc.solar.ui.PanelsScreen
import org.pvsc.solar.ui.PlacePicker
import org.pvsc.solar.ui.PvsInfo
import org.pvsc.solar.ui.PvsWaiting
import org.pvsc.solar.ui.PvscTheme
import org.pvsc.solar.ui.RemoteInfo
import org.pvsc.solar.ui.SetupScreen
import org.pvsc.solar.ui.ThemeMode
import org.pvsc.solar.ui.ago
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.Flow

class MainActivity : ComponentActivity() {
    private val vm: MainViewModel by viewModels()

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        enableEdgeToEdge()
        if (savedInstanceState == null) handleLink(intent)
        val version = packageManager.getPackageInfo(packageName, 0).versionName ?: "?"
        val discover = { discoverCollectors(applicationContext) }
        setContent {
            val dark = when (vm.themeMode) { ThemeMode.System -> isSystemInDarkTheme(); ThemeMode.Light -> false; ThemeMode.Dark -> true }
            // status and navigation bar icons follow the app's own light or night colours
            LaunchedEffect(dark) {
                val bars = SystemBarStyle.auto(android.graphics.Color.TRANSPARENT, android.graphics.Color.TRANSPARENT) { dark }
                enableEdgeToEdge(statusBarStyle = bars, navigationBarStyle = bars)
            }
            PvscTheme(vm.themeMode) { App(version, discover, vm) }
        }
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        handleLink(intent)
    }

    /**
     * pvsc://connect?address=192.168.1.20:8080, from the page the dashboard's QR code opens, and
     * pvsc://pair?address=...&secret=..., from its "Add a phone" code (remote access)
     */
    private fun handleLink(i: Intent?) {
        val u = i?.data ?: return
        if (u.scheme != "pvsc") return
        val base = u.getQueryParameter("address")?.let { normalizeAddress(it) } ?: return
        when (u.host) {
            "connect" -> vm.offer(base)
            "pair" -> u.getQueryParameter("secret")?.takeIf { it.matches(Regex("[A-Za-z0-9_-]{16,64}")) }?.let { vm.offerPair(base, it) }
        }
    }
}

private enum class Tab(val label: String) { Now("Now"), History("History"), Panels("Panels") }

/** Four rectangles: a solar panel, for the Panels tab. */
private val PanelsIcon: ImageVector by lazy {
    ImageVector.Builder("Panels", 24.dp, 24.dp, 24f, 24f).apply {
        path(fill = androidx.compose.ui.graphics.SolidColor(Color.Black)) {
            moveTo(3f, 5f); lineTo(11f, 5f); lineTo(11f, 11f); lineTo(3f, 11f); close()
            moveTo(13f, 5f); lineTo(21f, 5f); lineTo(21f, 11f); lineTo(13f, 11f); close()
            moveTo(3f, 13f); lineTo(11f, 13f); lineTo(11f, 19f); lineTo(3f, 19f); close()
            moveTo(13f, 13f); lineTo(21f, 13f); lineTo(21f, 19f); lineTo(13f, 19f); close()
        }
    }.build()
}

@OptIn(ExperimentalMaterial3Api::class)
@Composable
private fun App(version: String, discover: () -> Flow<Found>, vm: MainViewModel = viewModel()) {
    var tab by rememberSaveable { mutableStateOf(Tab.Now) }
    var settings by rememberSaveable { mutableStateOf(false) }
    val s = vm.summary
    val context = androidx.compose.ui.platform.LocalContext.current.applicationContext
    // keeps each tab as it was left (History's dates, the scroll position) while a day, Settings or another tab is shown
    val tabState = rememberSaveableStateHolder()

    // refresh every 10 s while the app is on screen, never in the background
    LifecycleStartEffect(vm) {
        vm.startPolling()
        onStopOrDispose { vm.stopPolling() }
    }
    LaunchedEffect(vm.address, vm.pvsOnly) { if (vm.address != null && vm.history == null) vm.loadHistory() }
    // ticks once a second so "updated 5 s ago" stays true between refreshes
    var nowMs by remember { mutableLongStateOf(System.currentTimeMillis()) }
    LaunchedEffect(Unit) { while (true) { delay(1000); nowMs = System.currentTimeMillis() } }

    PairDialogs(vm)

    // a PVS read directly has nothing saved to show while it is asked the first time
    if (!vm.ready || (s == null && !vm.pvsOnly) || settings || vm.offeredAddress != null) {
        BackHandler(enabled = settings || (vm.offeredAddress != null && vm.ready)) { settings = false; vm.clearOffer() }
        Scaffold { pad ->
            SetupScreen(
                current = vm.address,
                contentPadding = pad,
                connect = { vm.connect(it) },
                onDone = if (vm.ready && (s != null || vm.pvsOnly)) ({ settings = false; vm.clearOffer() }) else null,
                appVersion = version,
                discover = discover,
                themeMode = vm.themeMode,
                onThemeMode = { vm.setTheme(it) },
                offered = vm.offeredAddress,
                onDismissOffer = { vm.clearOffer() },
                remote = vm.remote?.let { r -> RemoteInfo(r.name, r.pairedAt, r.endpoints, vm.viaInternet, vm.pairingProblem) },
                onForgetRemote = { vm.forgetRemote() },
                notifyAlerts = vm.notifyAlerts,
                onNotifyAlerts = { vm.changeNotifyAlerts(it) },
                placeName = vm.place.name.takeIf { vm.places.size > 1 },
                onCancelNewPlace = if (!vm.ready && vm.places.size > 1) ({ vm.cancelNewPlace() }) else null,
                sources = s?.sources?.takeIf { !vm.direct },
                pvs = PvsInfo(vm.pvs?.host, vm.pvsOnly, vm.pvsChosen, standIn = vm.direct && !vm.pvsOnly),
                findPvs = { findPvs(context) },
                connectPvs = { host, chosen -> vm.connectPvs(host, chosen) },
                onUsePvsapp = { vm.usePvsapp(); settings = false },
                onShowEverything = { vm.setShowEverything(it) },
                changingShowEverything = vm.changingShowEverything,
                showEverythingError = vm.showEverythingError,
                money = vm.summary?.money,
                onPrice = { vm.setElectricityPrice(it) },
                changingPrice = vm.changingPrice,
                priceError = vm.priceError,
            )
        }
        return
    }

    vm.dayKey?.let { key ->
        BackHandler { vm.closeDay() }
        val src = s?.sources ?: Sources()
        DayScreen(
            key, vm.dayKeys(), dayOf = { vm.days[it]?.forSources(src) }, problemOf = { vm.dayProblems[it] },
            onDay = { vm.openDay(it) }, onBack = { vm.closeDay() }, onRetry = { vm.openDay(it) }, src = src,
        )
        return
    }

    Scaffold(
        topBar = {
            TopAppBar(
                title = {
                    Column {
                        PlacePicker(
                            vm.place, vm.places, pairedHere = vm.remote != null,
                            onSwitch = { vm.switchPlace(it) }, onAdd = { vm.addPlace(it) },
                            onRename = { vm.renamePlace(vm.place.id, it) }, onRemove = { vm.removePlace(vm.place.id) },
                        )
                        StatusLine(vm, nowMs)
                    }
                },
                actions = {
                    IconButton(onClick = { settings = true }) { Icon(Icons.Filled.Settings, contentDescription = "Settings") }
                },
                colors = TopAppBarDefaults.topAppBarColors(containerColor = MaterialTheme.colorScheme.background),
            )
        },
        bottomBar = {
            NavigationBar {
                // no per-panel data (a central inverter): no Panels tab (Sources)
                Tab.entries.filter { it != Tab.Panels || s?.sources?.showPanels == true }.forEach { t ->
                    NavigationBarItem(
                        selected = tab == t,
                        onClick = { tab = t; if (t == Tab.History) vm.loadHistory() },
                        icon = {
                            Icon(
                                when (t) { Tab.Now -> Icons.Filled.Home; Tab.History -> Icons.Filled.DateRange; Tab.Panels -> PanelsIcon },
                                contentDescription = null,
                            )
                        },
                        label = { Text(t.label) },
                    )
                }
            }
        },
    ) { pad ->
        PullToRefreshBox(isRefreshing = vm.refreshing, onRefresh = { vm.refreshNow() }, modifier = Modifier.fillMaxSize()) {
            val inner = PaddingValues(top = pad.calculateTopPadding(), bottom = pad.calculateBottomPadding())
            tabState.SaveableStateProvider("${vm.place.id}/$tab") {
                if (vm.pvsOnly && tab == Tab.History) NoHistoryScreen(inner, pvsappHere = vm.address != null)
                else if (s == null) PvsWaiting(vm.problem, inner)
                else when (tab) {
                    Tab.Now -> NowScreen(s, inner, onPanels = { tab = Tab.Panels })
                    Tab.History -> HistoryScreen(vm.history?.forSources(s.sources), vm.historyProblem, inner, onOpenDay = { vm.openDay(it) }, src = s.sources)
                    Tab.Panels -> if (s.sources.showPanels) PanelsScreen(s, inner) else NowScreen(s, inner, onPanels = {})
                }
            }
        }
    }
}

/** Asks before pairing for remote access (a pvsc://pair link), then says how it went. */
@Composable
private fun PairDialogs(vm: MainViewModel) {
    vm.pairOffer?.let { o ->
        // the suggestion changes when the collector turns out to be a known place
        var name by rememberSaveable(o.placeId) { mutableStateOf(o.name) }
        AlertDialog(
            onDismissRequest = { vm.dismissPair() },
            title = { Text("Use the app away from home?") },
            text = {
                Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
                    Text(
                        "This phone will be able to read your solar data from anywhere, over an encrypted connection to " +
                            "your collector at ${o.base.removePrefix("http://")}, and to turn Show everything on or off (Settings). " +
                            "Nothing else can be changed from the phone, and it can be removed on the dashboard at any time.",
                    )
                    OutlinedTextField(
                        value = name, onValueChange = { name = it }, singleLine = true, enabled = !vm.pairing,
                        label = { Text("Name of this place") }, placeholder = { Text("Home, Dad's house…") },
                        keyboardOptions = KeyboardOptions(capitalization = KeyboardCapitalization.Sentences),
                    )
                    Text(
                        if (o.placeId == null && vm.address != null)
                            "It's added as a new place. Switch between places by tapping the name at the top of the app."
                        else "Tap the name at the top of the app to switch between places.",
                        style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant,
                    )
                    vm.pairError?.let { Text(it, color = MaterialTheme.colorScheme.error) }
                }
            },
            confirmButton = {
                TextButton(onClick = { vm.pair(name) }, enabled = !vm.pairing) {
                    if (vm.pairing) CircularProgressIndicator(Modifier.size(18.dp), strokeWidth = 2.dp)
                    else Text(if (vm.pairError != null) "Try again" else "Set up")
                }
            },
            dismissButton = { TextButton(onClick = { vm.dismissPair() }, enabled = !vm.pairing) { Text("Not now") } },
        )
    }
    vm.pairDone?.let { msg ->
        AlertDialog(
            onDismissRequest = { vm.dismissPairDone() },
            title = { Text("Away from home") },
            text = { Text(msg) },
            confirmButton = { TextButton(onClick = { vm.dismissPairDone() }) { Text("OK") } },
        )
    }
}

/** "● Live · updated 5 s ago", or why the data may be old. */
@Composable
private fun StatusLine(vm: MainViewModel, nowMs: Long) {
    val s = vm.summary ?: return
    val ageS = ((nowMs - vm.summaryAt) / 1000).coerceAtLeast(0)
    val (color, text) = when {
        vm.problem != null -> Pal.warning to "${vm.problem} Data from ${ago(ageS)}."
        s.state != "ok" -> Pal.critical to "Collector can't reach the PVS"
        !vm.direct && vm.remote != null && vm.pairingProblem != null ->
            Pal.warning to "Live · updated ${if (ageS < 5) "now" else "${ageS}s ago"}. Away from home won't work: see Settings."
        vm.direct -> (if (vm.pvsOnly) Pal.good else Pal.warning) to
            (if (vm.pvsOnly) "Live from your PVS" else "pvsapp doesn't answer: live from your PVS") + " · updated ${if (ageS < 5) "now" else "${ageS}s ago"}"
        else -> Pal.good to "Live${if (vm.viaInternet) " via internet" else ""} · updated ${if (ageS < 5) "now" else "${ageS}s ago"}"
    }
    Row(verticalAlignment = Alignment.CenterVertically) {
        Box(Modifier.size(7.dp).clip(CircleShape).background(color))
        Spacer(Modifier.width(6.dp))
        Text(text, style = MaterialTheme.typography.labelMedium, color = MaterialTheme.colorScheme.onSurfaceVariant, maxLines = 2)
    }
}
