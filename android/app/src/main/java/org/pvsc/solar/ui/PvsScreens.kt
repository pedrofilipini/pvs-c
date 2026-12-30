package org.pvsc.solar.ui

import android.content.Intent
import android.net.Uri
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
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
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.launch
import org.pvsc.solar.data.PvsConfig
import org.pvsc.solar.data.pvsHost

/* The parts of the app for reading the PVS itself, without pvsapp (data/Pvs.kt). */

const val PVSAPP_LINK = "https://github.com/pedrofilipini/pvs-c"

/** What Settings shows about reading the PVS directly. */
data class PvsInfo(
    val host: String? = null,
    /** the PVS is what this place reads */
    val inUse: Boolean = false,
    /** the user chose it although there is a pvsapp */
    val chosen: Boolean = false,
    /** it fills in while pvsapp doesn't answer */
    val standIn: Boolean = false,
)

/** History without pvsapp: why there is none, and how to get it. */
@Composable
fun NoHistoryScreen(contentPadding: PaddingValues, pvsappHere: Boolean) {
    val ctx = LocalContext.current
    Column(
        Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(contentPadding).padding(24.dp),
        verticalArrangement = Arrangement.spacedBy(14.dp, Alignment.CenterVertically),
        horizontalAlignment = Alignment.CenterHorizontally,
    ) {
        Text("No history without pvsapp", style = MaterialTheme.typography.titleLarge, fontWeight = FontWeight.SemiBold, textAlign = TextAlign.Center)
        Text(
            "The app is reading your PVS directly. The PVS gives only what is happening right now, and the app " +
                "keeps no history of it.",
            textAlign = TextAlign.Center, color = MaterialTheme.colorScheme.onSurfaceVariant,
        )
        if (pvsappHere) Text(
            "Your history is in pvsapp. To see it, go to Settings and choose Use pvsapp again.",
            textAlign = TextAlign.Center, color = MaterialTheme.colorScheme.onSurfaceVariant,
        ) else {
            Text(
                "For history, install pvsapp on a computer that stays on, such as a Raspberry Pi. It is free, and this app " +
                    "switches to it when it finds it on your Wi‑Fi.",
                textAlign = TextAlign.Center, color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
            Button(onClick = { runCatching { ctx.startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(PVSAPP_LINK))) } }) { Text("Get pvsapp on GitHub") }
            Text(PVSAPP_LINK.removePrefix("https://"), style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
        }
    }
}

/** Before the first answer of a PVS that is read directly. */
@Composable
fun PvsWaiting(problem: String?, contentPadding: PaddingValues) {
    Column(
        Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(contentPadding).padding(24.dp),
        verticalArrangement = Arrangement.spacedBy(14.dp, Alignment.CenterVertically),
        horizontalAlignment = Alignment.CenterHorizontally,
    ) {
        if (problem == null) CircularProgressIndicator()
        Text(problem ?: "Asking your PVS…", textAlign = TextAlign.Center, color = MaterialTheme.colorScheme.onSurfaceVariant)
    }
}

/**
 * Settings and first start: read the PVS itself. [pvsappHere]: there is a pvsapp, set up or found
 * on the network, so choosing the PVS is a choice to keep.
 */
@Composable
internal fun PvsCard(
    info: PvsInfo,
    pvsappSet: Boolean,
    pvsappHere: Boolean,
    find: suspend () -> List<PvsConfig>,
    connect: suspend (host: String, chosen: Boolean) -> String?,
    onUsePvsapp: () -> Unit,
    onConnected: () -> Unit,
) {
    val scope = rememberCoroutineScope()
    var text by rememberSaveable { mutableStateOf(info.host ?: "") }
    var error by rememberSaveable { mutableStateOf<String?>(null) }
    var trying by remember { mutableStateOf<String?>(null) }
    var searching by remember { mutableStateOf(false) }
    var found by remember { mutableStateOf<List<PvsConfig>?>(null) }
    val small = MaterialTheme.typography.bodySmall
    val muted = MaterialTheme.colorScheme.onSurfaceVariant

    fun go(host: String) {
        trying = host
        error = null
        scope.launch {
            error = connect(host, pvsappHere)
            trying = null
            if (error == null) onConnected()
        }
    }
    fun goTyped() {
        val h = pvsHost(text)
        if (h == null) error = "That doesn't look like an address. Example: 192.168.1.50" else go(h)
    }

    Card(colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.surfaceContainer)) {
        Column(Modifier.fillMaxWidth().padding(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
            Text(if (pvsappSet || info.inUse) "Read the PVS directly" else "No pvsapp? Read the PVS directly", style = MaterialTheme.typography.titleSmall, fontWeight = FontWeight.SemiBold)
            Text(
                "Shows only what is happening right now, and only on the home Wi‑Fi. The widgets show solar and home use. " +
                    "No history, alerts or notifications: those need pvsapp.",
                style = small, color = muted,
            )
            if (info.inUse) {
                Text(
                    "In use now: the PVS at ${info.host}." + when {
                        pvsappSet -> " Notifications still use pvsapp."
                        info.chosen -> ""
                        else -> " If pvsapp shows up on this Wi‑Fi, the app switches to it."
                    },
                    style = small,
                )
                if (pvsappSet) Button(onClick = onUsePvsapp) { Text("Use pvsapp again") }
            } else if (info.standIn) Text("pvsapp doesn't answer, so the app is reading the PVS at ${info.host} until it does.", style = small, color = Pal.warning)
            found?.forEach { p ->
                Row(verticalAlignment = Alignment.CenterVertically) {
                    Text("PVS at ${p.host}", Modifier.weight(1f), fontWeight = FontWeight.Medium)
                    if (trying == p.host) CircularProgressIndicator(Modifier.size(22.dp), strokeWidth = 2.5.dp)
                    else Button(onClick = { go(p.host) }, enabled = trying == null) { Text("Use") }
                }
            }
            if (found?.isEmpty() == true) Text("No PVS found on this Wi‑Fi. If you know its address, type it below.", style = small, color = muted)
            Row(verticalAlignment = Alignment.CenterVertically) {
                TextButton(
                    onClick = { searching = true; scope.launch { found = runCatching { find() }.getOrDefault(emptyList()); searching = false } },
                    enabled = !searching && trying == null, contentPadding = PaddingValues(0.dp),
                ) { Text(if (searching) "Looking for your PVS…" else "Find my PVS") }
                if (searching) { Spacer(Modifier.width(10.dp)); CircularProgressIndicator(Modifier.size(18.dp), strokeWidth = 2.dp) }
            }
            Row(verticalAlignment = Alignment.CenterVertically) {
                OutlinedTextField(
                    value = text, onValueChange = { text = it; error = null }, singleLine = true, isError = error != null,
                    label = { Text("PVS address") }, placeholder = { Text("192.168.1.50") },
                    keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Uri, imeAction = ImeAction.Go, autoCorrectEnabled = false),
                    keyboardActions = KeyboardActions(onGo = { if (trying == null) goTyped() }),
                    modifier = Modifier.weight(1f),
                )
                Spacer(Modifier.width(10.dp))
                if (trying != null && trying == pvsHost(text)) CircularProgressIndicator(Modifier.size(22.dp), strokeWidth = 2.5.dp)
                else Button(onClick = { goTyped() }, enabled = trying == null && text.isNotBlank()) { Text("Use") }
            }
            error?.let { Text(it, color = MaterialTheme.colorScheme.error, style = small) }
        }
    }
}
