package org.pvsc.solar.ui

import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Card
import androidx.compose.material3.CardDefaults
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.lerp
import androidx.compose.ui.graphics.luminance
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import org.pvsc.solar.data.Panel
import org.pvsc.solar.data.Summary
import org.pvsc.solar.data.groupStat
import org.pvsc.solar.data.middle

@Composable
fun PanelsScreen(s: Summary, contentPadding: PaddingValues) {
    if (s.onlyLive) return LivePanelsScreen(s, contentPadding)
    var selected by rememberSaveable { mutableStateOf<String?>(null) }
    val map = roofRows(s.layout, s.panels.map { RoofPanel(it.serial, it.todayKwh, it.reporting) })
    val placed = map.flatten().mapNotNull { it?.panel?.serial }.toSet()
    val unplaced = s.panels.filter { it.serial !in placed }
    val maxToday = (s.panels.maxOfOrNull { it.todayKwh ?: 0.0 } ?: 0.0).coerceAtLeast(0.001)   // no panels yet right after pvsapp starts
    val reporting = s.panels.filter { it.reporting }.sortedByDescending { it.todayKwh ?: 0.0 }
    val silent = s.panels.filter { !it.reporting }
    val missing = (s.panelsExpected - s.panels.size).coerceAtLeast(0)
    // each panel against the middle panel of its own group (faces of the roof; one group: the whole roof)
    val median = groupStat(s.groups, reporting.mapNotNull { p -> p.todayKwh?.let { p.serial to it } }, ::middle)
    val totalToday = s.panels.sumOf { it.todayKwh ?: 0.0 }

    LazyColumn(
        contentPadding = PaddingValues(
            start = 16.dp, end = 16.dp,
            top = contentPadding.calculateTopPadding() + 4.dp,
            bottom = contentPadding.calculateBottomPadding() + 16.dp,
        ),
        verticalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        item {
            Row(horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                StatTile(
                    "Reporting", "${s.panelsReporting} of ${s.panelsExpected}",
                    if (s.panelsReporting >= s.panelsExpected) Pal.good else Pal.warning, Modifier.weight(1f),
                )
                StatTile("Panels made today", kwh(totalToday), Pal.solar, Modifier.weight(1f))
            }
        }
        if (map.isNotEmpty()) {
            item {
                Card(colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.surfaceContainer)) {
                    Column(Modifier.padding(16.dp)) {
                        Text("Your roof", style = MaterialTheme.typography.titleMedium, fontWeight = FontWeight.SemiBold)
                        Text("Brighter = more energy today. Tap a panel for details.", style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
                        Spacer(Modifier.height(12.dp))
                        val drawing = s.map
                        if (drawing != null) RoofDrawing(drawing, s.panels.map { RoofPanel(it.serial, it.todayKwh, it.reporting) }, selected, s.groups) { selected = it }
                        else RoofMap(map, selected, s.groups) { selected = it }
                    }
                }
            }
        }
        if (silent.isNotEmpty() || missing > 0) {
            item {
                AlertCard(
                    org.pvsc.solar.data.Alert(
                        "warning", "panels_silent",
                        "${silent.size + missing} panel${if (silent.size + missing == 1) "" else "s"} not reporting",
                        buildString {
                            if (silent.isNotEmpty()) append(silent.joinToString { shortSerial(it.serial) + (it.state?.let { st -> " ($st)" } ?: "") })
                            if (missing > 0) append((if (silent.isNotEmpty()) "; " else "") + "$missing expected panel${if (missing == 1) "" else "s"} not registered in the PVS")
                            append(". A panel that stays silent on sunny days usually has a failed microinverter: contact your installer with its serial number.")
                        },
                    ),
                )
            }
        }
        item { Text("Today, best first", style = MaterialTheme.typography.titleSmall, modifier = Modifier.padding(top = 4.dp)) }
        items(reporting.size) { i ->
            val p = reporting[i]
            val m = median[p.serial]
            val vsMedian = if (m != null && m > 0.05 && p.todayKwh != null) p.todayKwh / m else null
            Row(
                Modifier.fillMaxWidth().clip(RoundedCornerShape(10.dp)).clickable { selected = p.serial }.padding(horizontal = 8.dp, vertical = 6.dp),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                Text(shortSerial(p.serial), style = MaterialTheme.typography.bodyMedium, modifier = Modifier.width(70.dp))
                Box(Modifier.weight(1f).height(8.dp).clip(RoundedCornerShape(4.dp)).background(MaterialTheme.colorScheme.surfaceContainerHigh)) {
                    Box(Modifier.fillMaxWidth(((p.todayKwh ?: 0.0) / maxToday).toFloat().coerceIn(0f, 1f)).height(8.dp).background(Pal.solar))
                }
                Text(p.todayKwh?.let { num(it, 2) + " kWh" } ?: "–", style = MaterialTheme.typography.bodyMedium, textAlign = TextAlign.End, modifier = Modifier.width(80.dp))
                Text(
                    vsMedian?.let { pct(it) } ?: "",
                    style = MaterialTheme.typography.labelSmall, textAlign = TextAlign.End, modifier = Modifier.width(44.dp),
                    color = if (vsMedian != null && vsMedian < 0.85) Pal.warning else MaterialTheme.colorScheme.onSurfaceVariant,
                )
            }
        }
        item {
            Text(
                (if (s.groups != null) groupsText(s.groups) + " " else "") +
                "The % compares each panel with the middle one${if (s.groups != null) " of its group" else ""}. A small, steady difference is normal (shade, angle); one that keeps dropping over the weeks points to a panel losing output.",
                style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
        }
        if (unplaced.isNotEmpty() && map.isNotEmpty()) {
            item {
                Text(
                    "Not on the roof map: " + unplaced.joinToString { shortSerial(it.serial) } + ". Add them to panel_layout in pvsapp.ini.",
                    style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
            }
        }
    }

    s.panels.firstOrNull { it.serial == selected }?.let { p ->
        val pos = map.flatten().firstOrNull { it?.panel?.serial == p.serial }
        AlertDialog(
            onDismissRequest = { selected = null },
            confirmButton = { TextButton(onClick = { selected = null }) { Text("Close") } },
            title = { Text("Panel ${shortSerial(p.serial)}") },
            text = {
                Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
                    Fact("Status", if (p.reporting) "Reporting" else "Not reporting" + (p.state?.let { " ($it)" } ?: ""))
                    if (pos != null) Fact("Position", "Row ${pos.row + 1}, panel ${pos.col + 1}")
                    Fact("Power at last report", p.kw?.let { "${num(it * 1000, 0)} W" } ?: "–")
                    Fact("Energy today", kwh(p.todayKwh))
                    Fact("Last report", p.lastReport?.let { ago(s.now - it) } ?: "none since the PVS started")
                    Fact("Serial number", p.serial)
                }
            },
        )
    }
}

/**
 * The panels as the PVS itself tells them, without pvsapp: each one's power at its last report.
 * The PVS knows no energy per day, no roof, and leaves out a panel that stopped working.
 */
@Composable
private fun LivePanelsScreen(s: Summary, contentPadding: PaddingValues) {
    var selected by rememberSaveable { mutableStateOf<String?>(null) }
    val muted = MaterialTheme.colorScheme.onSurfaceVariant
    val (on, off) = s.panels.partition { it.reporting }
    val sorted = on.sortedByDescending { it.kw ?: 0.0 }
    val max = (sorted.firstOrNull()?.kw ?: 0.0).coerceAtLeast(0.001)
    val mid = middle(on.mapNotNull { it.kw })
    LazyColumn(
        contentPadding = PaddingValues(
            start = 16.dp, end = 16.dp,
            top = contentPadding.calculateTopPadding() + 4.dp,
            bottom = contentPadding.calculateBottomPadding() + 16.dp,
        ),
        verticalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        item {
            Row(horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                StatTile("Reporting", if (off.isEmpty()) "${on.size}" else "${on.size} of ${s.panels.size}", if (on.isEmpty()) MaterialTheme.colorScheme.outline else Pal.good, Modifier.weight(1f))
                StatTile("Panels added up", kw(on.sumOf { it.kw ?: 0.0 }) + " kW", Pal.solar, Modifier.weight(1f))
            }
        }
        item { Text(if (on.isEmpty()) "No panel has reported in the last 30 minutes. That is normal at night." else "Power at the last report, highest first", style = MaterialTheme.typography.titleSmall, modifier = Modifier.padding(top = 4.dp)) }
        items(sorted.size + off.size) { i ->
            val p = if (i < sorted.size) sorted[i] else off[i - sorted.size]
            val w = p.kw?.takeIf { p.reporting }
            Row(
                Modifier.fillMaxWidth().clip(RoundedCornerShape(10.dp)).clickable { selected = p.serial }.padding(horizontal = 8.dp, vertical = 6.dp),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                Text(shortSerial(p.serial), style = MaterialTheme.typography.bodyMedium, modifier = Modifier.width(70.dp))
                Box(Modifier.weight(1f).height(8.dp).clip(RoundedCornerShape(4.dp)).background(MaterialTheme.colorScheme.surfaceContainerHigh)) {
                    Box(Modifier.fillMaxWidth(((w ?: 0.0) / max).toFloat().coerceIn(0f, 1f)).height(8.dp).background(Pal.solar))
                }
                Text(w?.let { num(it * 1000, 0) + " W" } ?: "–", style = MaterialTheme.typography.bodyMedium, textAlign = TextAlign.End, modifier = Modifier.width(80.dp))
                Text(
                    if (w != null && mid != null && mid > 0.02) pct(w / mid) else "",
                    style = MaterialTheme.typography.labelSmall, textAlign = TextAlign.End, modifier = Modifier.width(44.dp), color = muted,
                )
            }
        }
        item {
            Text(
                "Each panel reports every 5 to 10 minutes. The % compares it with the middle panel at that moment, so a passing " +
                    "shadow shows too. A panel that stopped working may be missing here: the PVS leaves it out of its list. " +
                    "Energy per day, the roof map and alerts need pvsapp.",
                style = MaterialTheme.typography.bodySmall, color = muted,
            )
        }
    }
    s.panels.firstOrNull { it.serial == selected }?.let { p ->
        AlertDialog(
            onDismissRequest = { selected = null },
            confirmButton = { TextButton(onClick = { selected = null }) { Text("Close") } },
            title = { Text("Panel ${shortSerial(p.serial)}") },
            text = {
                Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
                    Fact("Power at last report", p.kw?.let { "${num(it * 1000, 0)} W" } ?: "–")
                    Fact("Last report", p.lastReport?.let { ago(s.now - it) } ?: "–")
                    Fact("Energy since install", kwh(p.lifetimeKwh))
                    Fact("Serial number", p.serial)
                }
            },
        )
    }
}

@Composable
private fun Fact(label: String, value: String) {
    Row {
        Text(label, style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant, modifier = Modifier.weight(1f))
        Text(value, style = MaterialTheme.typography.bodyMedium, fontWeight = FontWeight.Medium)
    }
}

