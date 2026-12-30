package org.pvsc.solar.ui

import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Button
import androidx.compose.material3.Card
import androidx.compose.material3.CardDefaults
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.RadioButton
import androidx.compose.material3.SegmentedButton
import androidx.compose.material3.SegmentedButtonDefaults
import androidx.compose.material3.SingleChoiceSegmentedButtonRow
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateListOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.material3.Switch
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import android.Manifest
import android.os.Build
import org.pvsc.solar.widget.AlertNotifier
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.unit.dp
import androidx.compose.ui.semantics.Role
import org.pvsc.solar.data.Found
import org.pvsc.solar.data.PairingProblem
import org.pvsc.solar.data.Money
import org.pvsc.solar.data.PvsConfig
import org.pvsc.solar.data.Sources
import org.pvsc.solar.data.normalizeAddress
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.withTimeoutOrNull
import kotlinx.coroutines.launch

/** What Settings shows about remote access. */
data class RemoteInfo(
    val name: String?, val pairedAt: Long, val endpoints: List<String>, val viaInternet: Boolean,
    val problem: PairingProblem? = null,
)

/**
 * First start (and Settings): which collector to use. The phone looks for pvsapp on the network
 * by itself ([discover]); the address can also be typed, or come from the dashboard's QR code
 * ([offered], shown for the user to confirm). [connect] tries an address and returns null when
 * it worked, or what went wrong.
 */
@Composable
fun SetupScreen(
    current: String?,
    contentPadding: PaddingValues,
    connect: suspend (String) -> String?,
    onDone: (() -> Unit)?,
    appVersion: String,
    discover: () -> Flow<Found>,
    themeMode: ThemeMode = ThemeMode.System,
    onThemeMode: (ThemeMode) -> Unit = {},
    offered: String? = null,
    onDismissOffer: () -> Unit = {},
    remote: RemoteInfo? = null,
    onForgetRemote: () -> Unit = {},
    notifyAlerts: Boolean = false,
    onNotifyAlerts: (Boolean) -> Unit = {},
    /** The place being set up, when the phone has more than one (null: just one, say nothing). */
    placeName: String? = null,
    /** A place was just added and has no collector yet: lets the user go back instead. */
    onCancelNewPlace: (() -> Unit)? = null,
    /** what the collector measures and whether Show everything is on (null: not known yet) */
    sources: Sources? = null,
    onShowEverything: (Boolean) -> Unit = {},
    changingShowEverything: Boolean = false,
    showEverythingError: String? = null,
    /** the collector's electricity price (null: not known yet, or its pvsapp is older) */
    money: Money? = null,
    onPrice: (String) -> Unit = {},
    changingPrice: Boolean = false,
    priceError: String? = null,
    /** reading the PVS itself, without pvsapp */
    pvs: PvsInfo = PvsInfo(),
    findPvs: suspend () -> List<PvsConfig> = { emptyList() },
    connectPvs: suspend (host: String, chosen: Boolean) -> String? = { _, _ -> null },
    onUsePvsapp: () -> Unit = {},
) {
    var text by rememberSaveable { mutableStateOf(current?.removePrefix("http://") ?: "") }
    var error by rememberSaveable { mutableStateOf<String?>(null) }
    /** the address being tried, to show a spinner next to it */
    var trying by rememberSaveable { mutableStateOf<String?>(null) }
    var search by rememberSaveable { mutableIntStateOf(0) }
    var searching by remember { mutableStateOf(false) }
    val found = remember { mutableStateListOf<Found>() }
    val scope = rememberCoroutineScope()

    LaunchedEffect(search) {
        searching = true
        found.clear()
        runCatching {
            withTimeoutOrNull(10_000) {
                discover().collect { f -> if (found.none { it.address == f.address }) found += f }
            }
        }
        searching = false
    }

    fun go(base: String) {
        trying = base
        error = null
        scope.launch {
            error = connect(base)
            trying = null
            if (error == null) onDone?.invoke()
        }
    }
    fun goTyped() {
        val base = normalizeAddress(text)
        if (base == null) { error = "That doesn't look like an address. Example: 192.168.1.20:8080"; return }
        go(base)
    }
    val busy = trying != null

    Column(
        Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(contentPadding).padding(20.dp),
        verticalArrangement = Arrangement.spacedBy(14.dp),
    ) {
        Text(
            when {
                current != null -> "Collector"
                pvs.inUse -> "Your PVS"
                placeName != null -> "Connect to the collector at $placeName"
                else -> "Connect to your solar collector"
            },
            style = MaterialTheme.typography.headlineSmall, fontWeight = FontWeight.SemiBold,
        )
        if (placeName != null && current != null) Text(
            "For $placeName. To change places, tap the name at the top of the app.",
            style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant,
        )

        if (offered != null) {
            Card(colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.secondaryContainer)) {
                Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    Text("Connect to ${offered.removePrefix("http://")}?", style = MaterialTheme.typography.titleMedium, fontWeight = FontWeight.SemiBold)
                    Text("This address came from a link, such as the QR code on your collector's dashboard.", style = MaterialTheme.typography.bodySmall)
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        Button(onClick = { go(offered) }, enabled = !busy) { Text("Connect") }
                        if (trying == offered) { Spacer(Modifier.width(14.dp)); CircularProgressIndicator(Modifier.size(22.dp), strokeWidth = 2.5.dp) }
                        Spacer(Modifier.weight(1f))
                        TextButton(onClick = onDismissOffer) { Text("Not now") }
                    }
                }
            }
        }

        Card(colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.surfaceContainer)) {
            Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
                Row(verticalAlignment = Alignment.CenterVertically) {
                    Text("On your network", style = MaterialTheme.typography.titleMedium, fontWeight = FontWeight.SemiBold, modifier = Modifier.weight(1f))
                    if (searching) CircularProgressIndicator(Modifier.size(18.dp), strokeWidth = 2.dp)
                    else TextButton(onClick = { search++ }) { Text("Search again") }
                }
                found.forEach { f ->
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        Column(Modifier.weight(1f)) {
                            Text(f.name, style = MaterialTheme.typography.bodyLarge, fontWeight = FontWeight.Medium)
                            Text(
                                f.address.removePrefix("http://") + if (f.address == current) " · connected" else "",
                                style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant,
                            )
                        }
                        if (trying == f.address) CircularProgressIndicator(Modifier.size(22.dp), strokeWidth = 2.5.dp)
                        else Button(onClick = { go(f.address) }, enabled = !busy) { Text(if (f.address == current) "Use" else "Connect") }
                    }
                }
                if (found.isEmpty()) {
                    Text(
                        if (searching) "Looking for pvsapp on this Wi‑Fi…"
                        else "Nothing found. The phone must be on the same Wi‑Fi as the computer running pvsapp, and pvsapp must let " +
                            "phones connect (on Windows: tick \"Let phones and other computers on my network open the dashboard\" in its Settings). " +
                            "You can also type the address below: it's shown on the dashboard's System tab.",
                        style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant,
                    )
                }
            }
        }

        Text("Or type pvsapp's address", style = MaterialTheme.typography.titleSmall, fontWeight = FontWeight.SemiBold)
        OutlinedTextField(
            value = text,
            onValueChange = { text = it; error = null },
            label = { Text("Address") },
            placeholder = { Text("192.168.1.20:8080") },
            singleLine = true,
            isError = error != null,
            keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Uri, imeAction = ImeAction.Go, autoCorrectEnabled = false),
            keyboardActions = KeyboardActions(onGo = { if (!busy) goTyped() }),
            modifier = Modifier.fillMaxWidth(),
        )
        error?.let { Text(it, color = MaterialTheme.colorScheme.error, style = MaterialTheme.typography.bodyMedium) }
        Row(verticalAlignment = Alignment.CenterVertically) {
            Button(onClick = { goTyped() }, enabled = !busy && text.isNotBlank()) { Text("Connect") }
            if (busy && trying == normalizeAddress(text)) {
                Spacer(Modifier.width(14.dp))
                CircularProgressIndicator(Modifier.size(22.dp), strokeWidth = 2.5.dp)
            }
            if (onDone != null) {
                Spacer(Modifier.weight(1f))
                TextButton(onClick = onDone) { Text("Cancel") }
            } else if (onCancelNewPlace != null) {
                Spacer(Modifier.weight(1f))
                TextButton(onClick = onCancelNewPlace) { Text("Cancel") }
            }
        }
        PvsCard(
            pvs, pvsappSet = current != null, pvsappHere = current != null || found.isNotEmpty(),
            find = findPvs, connect = connectPvs, onUsePvsapp = onUsePvsapp, onConnected = { onDone?.invoke() },
        )

        Card(colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.surfaceContainer)) {
            Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
                Text("Appearance", style = MaterialTheme.typography.titleSmall, fontWeight = FontWeight.SemiBold)
                SingleChoiceSegmentedButtonRow(Modifier.fillMaxWidth()) {
                    ThemeMode.entries.forEachIndexed { i, m ->
                        SegmentedButton(
                            selected = themeMode == m,
                            onClick = { onThemeMode(m) },
                            shape = SegmentedButtonDefaults.itemShape(i, ThemeMode.entries.size),
                        ) { Text(m.label, maxLines = 1) }
                    }
                }
                Text("Auto follows the phone's dark mode. Day and Night stay as chosen, also the next time the app opens.", style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
            }
        }
        if (current != null) Card(colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.surfaceContainer)) {
            val ctx = LocalContext.current
            var denied by remember { mutableStateOf(false) }
            val ask = rememberLauncherForActivityResult(ActivityResultContracts.RequestPermission()) { ok ->
                denied = !ok
                onNotifyAlerts(ok)
            }
            Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                Row(verticalAlignment = Alignment.CenterVertically) {
                    Text("Notifications", style = MaterialTheme.typography.titleSmall, fontWeight = FontWeight.SemiBold, modifier = Modifier.weight(1f))
                    Switch(checked = notifyAlerts, onCheckedChange = { on ->
                        denied = false
                        if (on && Build.VERSION.SDK_INT >= 33 && !AlertNotifier.permitted(ctx)) ask.launch(Manifest.permission.POST_NOTIFICATIONS)
                        else onNotifyAlerts(on)
                    })
                }
                Text(
                    "Tell me when something goes wrong: the PVS stops answering, panels stop reporting, or there is no " +
                        "production during the day. The phone checks about every 15 minutes (less often when it is idle), " +
                        "on the home Wi‑Fi or, if this phone is paired for away from home, over the internet.",
                    style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
                if (denied) Text(
                    "Notifications are blocked for this app. Allow them in the phone's Settings › Apps › Solar › Notifications.",
                    style = MaterialTheme.typography.bodySmall, color = Pal.warning,
                )
            }
        }
        if (current != null && sources != null) Card(colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.surfaceContainer)) {
            // the switch changes it on the collector: only a phone paired for away from home may
            val canChange = remote != null && sources.phoneCanChange
            Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                Row(verticalAlignment = Alignment.CenterVertically) {
                    Text("Show everything", style = MaterialTheme.typography.titleSmall, fontWeight = FontWeight.SemiBold, modifier = Modifier.weight(1f))
                    if (changingShowEverything) CircularProgressIndicator(Modifier.size(20.dp).padding(end = 8.dp), strokeWidth = 2.dp)
                    Switch(
                        checked = sources.showEverything,
                        enabled = canChange && !changingShowEverything,
                        onCheckedChange = onShowEverything,
                    )
                }
                Text(
                    "Show home use, the grid and the panels even when your PVS doesn't measure them (a meter without " +
                        "current clamps reads 0). This changes it on the collector, so the dashboard, the widgets and " +
                        "other phones follow.",
                    style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
                val note = when {
                    remote == null -> "Only a phone paired for away from home can change this (see below)."
                    !sources.phoneCanChange ->
                        "The collector can't take this from the phone (its pvsapp is older, or away from home is off there). " +
                            "Set show_everything = 1 in pvsapp.ini, or on Windows use pvsapp's Settings."
                    sources.measuresAll -> "Your PVS measures everything, so this changes nothing you see."
                    else -> null
                }
                if (note != null) Text(note, style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
                if (showEverythingError != null) Text(showEverythingError, style = MaterialTheme.typography.bodySmall, color = Pal.warning)
            }
        }
        if (current != null && sources != null)
            PriceCard(money, paired = remote != null, canChange = remote != null && sources.phoneCanChange && money != null, onPrice, changingPrice, priceError)
        Card(colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.surfaceContainer)) {
            Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                Text("Give that computer a fixed address", style = MaterialTheme.typography.titleSmall, fontWeight = FontWeight.SemiBold)
                Text(
                    "Routers can hand out a different address after a restart, and then the app can't find the collector. " +
                        "In your router's settings, reserve the current address for the computer running pvsapp " +
                        "(look for \"DHCP reservation\", \"static lease\" or \"fixed IP\"). Do the same for your PVS.",
                    style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
            }
        }
        Card(colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.surfaceContainer)) {
            Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                Text("Away from home", style = MaterialTheme.typography.titleSmall, fontWeight = FontWeight.SemiBold)
                if (remote == null) {
                    Text(
                        "To see your solar data away from home too, pair this phone with the collector, once, on the home Wi‑Fi: " +
                            "open the dashboard on a computer, go to System › Away from home › Add a phone, and scan the code " +
                            "with this phone's camera. Each place pairs with its own collector.",
                        style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant,
                    )
                } else {
                    var confirmForget by remember { mutableStateOf(false) }
                    val here = current?.removePrefix("http://") ?: "this collector"
                    when (remote.problem) {
                        PairingProblem.RemoteOff -> Text(
                            "Away from home is turned off on the collector at $here, so the app can't reach it from " +
                                "outside. Turn it on in pvsapp's settings on that computer (remote_access = 1 in pvsapp.ini).",
                            style = MaterialTheme.typography.bodySmall, color = Pal.warning,
                        )
                        null -> {}
                    }
                    if (remote.problem == null) Text(
                        (if (remote.viaInternet) "Connected over the internet now. " else "Set up. ") +
                            "When the home network can't be reached, the app connects to " +
                            (remote.name ?: "your collector") + " over the internet, through an encrypted tunnel. " +
                            (if (remote.endpoints.isEmpty()) "The collector doesn't know your home's internet address yet; see the dashboard's System tab."
                            else "Home's internet address: ${remote.endpoints.joinToString(", ")}."),
                        style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant,
                    )
                    if (!confirmForget) TextButton(onClick = { confirmForget = true }, contentPadding = PaddingValues(0.dp)) { Text("Stop using it on this phone") }
                    else {
                        Text(
                            "Also remove this phone on the dashboard (System › Away from home), so its key stops working there too.",
                            style = MaterialTheme.typography.bodySmall,
                        )
                        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                            Button(onClick = { onForgetRemote(); confirmForget = false }) { Text("Stop") }
                            TextButton(onClick = { confirmForget = false }) { Text("Cancel") }
                        }
                    }
                }
            }
        }
        Spacer(Modifier.height(8.dp))
        Text("Version $appVersion", style = MaterialTheme.typography.labelSmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
    }
}

/** A price per kWh as typed ("0.17", "$0.17", "0,17"), as pvsapp takes it; null when it isn't one. */
fun priceTyped(s: String): String? =
    s.trim().removePrefix("$").trim().replace(',', '.').takeIf { t -> t.length <= 12 && Regex("""\d*\.?\d+""").matches(t) && t.toDouble() > 0 && t.toDouble() <= 5 }

/**
 * The electricity price, one for the collector and everything that shows its data: no money, the
 * U.S. average, one price typed here, or the price list on the collector (which is made there).
 */
@Composable
internal fun PriceCard(money: Money?, paired: Boolean, canChange: Boolean, onPrice: (String) -> Unit, changing: Boolean, error: String?) {
    val now = money?.setting ?: "off"
    val oneNow = now !in listOf("off", "average", "list")
    // "one price" is only picked here until a price is saved
    var typing by rememberSaveable(now) { mutableStateOf(oneNow) }
    var text by rememberSaveable(now) { mutableStateOf(if (oneNow) now else "") }
    val small = MaterialTheme.typography.bodySmall
    val muted = MaterialTheme.colorScheme.onSurfaceVariant
    Card(colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.surfaceContainer)) {
        Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                Text("Electricity price", style = MaterialTheme.typography.titleSmall, fontWeight = FontWeight.SemiBold, modifier = Modifier.weight(1f))
                if (changing) CircularProgressIndicator(Modifier.size(20.dp), strokeWidth = 2.dp)
            }
            Text(
                "Shows what your solar is worth in dollars. The price is kept on the collector, so the dashboard and other phones follow.",
                style = small, color = muted,
            )
            val enabled = canChange && !changing
            @Composable
            fun choice(label: String, selected: Boolean, onClick: () -> Unit) = Row(
                Modifier.fillMaxWidth().clickable(enabled = enabled, role = Role.RadioButton, onClick = onClick).padding(vertical = 6.dp),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                RadioButton(selected = selected, onClick = null, enabled = enabled)
                Spacer(Modifier.width(10.dp))
                Text(label, style = MaterialTheme.typography.bodyMedium)
            }
            choice("Don't show money", !typing && now == "off") { typing = false; if (now != "off") onPrice("off") }
            choice("U.S. average price", !typing && now == "average") { typing = false; if (now != "average") onPrice("average") }
            choice("My price per kWh", typing) { typing = true }
            if (typing) {
                val value = priceTyped(text)
                val save = { if (value != null && enabled) onPrice(value) }
                Row(verticalAlignment = Alignment.CenterVertically) {
                    OutlinedTextField(
                        value = text, onValueChange = { text = it }, singleLine = true, enabled = enabled,
                        label = { Text("Dollars per kWh") }, placeholder = { Text("0.17") }, prefix = { Text("$") },
                        isError = text.isNotBlank() && value == null,
                        keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Decimal, imeAction = ImeAction.Done),
                        keyboardActions = KeyboardActions(onDone = { save() }),
                        modifier = Modifier.weight(1f),
                    )
                    Spacer(Modifier.width(10.dp))
                    Button(onClick = save, enabled = enabled && value != null && value != now) { Text("Save") }
                }
                if (text.isNotBlank() && value == null) Text("Type the price in dollars: 17 cents is 0.17.", style = small, color = Pal.warning)
            }
            if (money?.hasList == true) choice("My price list", !typing && now == "list") { typing = false; if (now != "list") onPrice("list") }
            val note = when {
                !paired -> "Only a phone paired for away from home can change this (see below)."
                !canChange ->
                    "The collector can't take this from the phone (its pvsapp is older, or away from home is off there). " +
                        "Set electricity_price in pvsapp.ini, or on Windows use pvsapp's Settings."
                !money!!.hasList ->
                    "Does your price depend on how much you use, or do you get a fixed credit for solar? Make a price list on the collector " +
                        "(the dashboard's FAQ explains how), and it can be chosen here."
                else -> null
            }
            if (note != null) Text(note, style = small, color = muted)
            if (!money?.error.isNullOrEmpty()) Text("In pvsapp.ini: ${money?.error}", style = small, color = Pal.warning)
            if (error != null) Text(error, style = small, color = Pal.warning)
        }
    }
}
