package org.pvsc.solar.ui

import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.pager.HorizontalPager
import androidx.compose.foundation.pager.rememberPagerState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material3.Button
import androidx.compose.material3.Card
import androidx.compose.material3.CardDefaults
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Text
import androidx.compose.material3.TopAppBar
import androidx.compose.material3.TopAppBarDefaults
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.runtime.snapshotFlow
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import org.pvsc.solar.data.Sources
import org.pvsc.solar.data.DayDetail
import org.pvsc.solar.data.PanelDay
import org.pvsc.solar.data.groupStat
import org.pvsc.solar.data.middle

/**
 * One day in detail, opened from the History tab: the day's totals and curve, then every panel:
 * its power through the day, where it sits on the roof, and how its energy compares with the
 * others. Selecting a panel (on the chart, the roof or in the list) highlights it everywhere.
 * Sliding sideways goes to the next or previous of [keys]; a picked panel stays picked, to follow it from day to day.
 */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun DayScreen(
    key: String,
    keys: List<String>,
    dayOf: (String) -> DayDetail?,
    problemOf: (String) -> String?,
    onDay: (String) -> Unit,
    onBack: () -> Unit,
    onRetry: (String) -> Unit,
    src: Sources = Sources(),
) {
    val pager = rememberPagerState(initialPage = keys.indexOf(key).coerceAtLeast(0)) { keys.size }
    val shown by rememberUpdatedState(keys)
    val open by rememberUpdatedState(key)
    val turnedTo by rememberUpdatedState(onDay)
    LaunchedEffect(pager) {
        snapshotFlow { shown.getOrNull(pager.settledPage) }.collect { if (it != null && it != open) turnedTo(it) }
    }
    val title = keys.getOrNull(pager.currentPage) ?: key
    var selected by rememberSaveable { mutableStateOf<String?>(null) }
    Scaffold(
        topBar = {
            TopAppBar(
                title = { Text(periodLabel(title) + " " + title.take(4), style = MaterialTheme.typography.titleLarge) },
                navigationIcon = { IconButton(onClick = onBack) { Icon(Icons.AutoMirrored.Filled.ArrowBack, contentDescription = "Back") } },
                colors = TopAppBarDefaults.topAppBarColors(containerColor = MaterialTheme.colorScheme.background),
            )
        },
    ) { pad ->
        HorizontalPager(pager, Modifier.fillMaxSize(), key = { keys.getOrElse(it) { _ -> "" } }) { page ->
            val k = keys.getOrNull(page) ?: return@HorizontalPager
            val d = dayOf(k)
            val problem = problemOf(k)
            when {
                d != null -> DayContent(d, pad, src, selected) { selected = it }
                problem != null -> Column(
                    Modifier.fillMaxSize().padding(pad).padding(24.dp),
                    verticalArrangement = Arrangement.Center, horizontalAlignment = Alignment.CenterHorizontally,
                ) {
                    Text(problem, textAlign = TextAlign.Center, color = MaterialTheme.colorScheme.onSurfaceVariant)
                    Spacer(Modifier.height(12.dp))
                    Button(onClick = { onRetry(k) }) { Text("Try again") }
                }
                else -> Box(Modifier.fillMaxSize().padding(pad), contentAlignment = Alignment.Center) { CircularProgressIndicator() }
            }
        }
    }
}

@Composable
private fun DayContent(d: DayDetail, pad: PaddingValues, src: Sources, selected: String?, onSelected: (String?) -> Unit) {
    val withData = d.panels.filter { it.kwh != null }.sortedByDescending { it.kwh }
    val without = d.panels.filter { it.kwh == null }
    val maxKwh = withData.maxOfOrNull { it.kwh!! }?.coerceAtLeast(0.001) ?: 0.001
    val median = groupStat(d.groups, withData.map { it.serial to it.kwh!! }, ::middle)   // within its own group
    val roof = roofRows(d.layout, d.panels.map { RoofPanel(it.serial, it.kwh, it.kwh != null) })
    val isToday = d.now in d.start until d.end
    val sel = d.panels.firstOrNull { it.serial == selected }
    fun toggle(sn: String) { onSelected(if (selected == sn) null else sn) }

    LazyColumn(
        contentPadding = PaddingValues(start = 16.dp, end = 16.dp, top = pad.calculateTopPadding() + 4.dp, bottom = pad.calculateBottomPadding() + 16.dp),
        verticalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        item {
            Row(horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                StatTile("Solar produced" + if (isToday) " so far" else "", kwh(d.energy?.solarKwh), Pal.solar, Modifier.weight(1f))
                if (src.showHome) StatTile("Home used", kwh(d.energy?.homeKwh), Pal.home, Modifier.weight(1f))
            }
        }
        if (d.curve.isNotEmpty()) {
            item {
                Card(colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.surfaceContainer)) {
                    Column(Modifier.padding(16.dp)) {
                        Text("Through the day", style = MaterialTheme.typography.titleMedium, fontWeight = FontWeight.SemiBold)
                        Text(
                            "Hold and slide on the curve to read it. Slide the page for the day before or after.",
                            style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant,
                        )
                        Spacer(Modifier.height(10.dp))
                        DayChart(d.curve, d.start, emptyList(), d.start, d.now, showNow = isToday)
                        Spacer(Modifier.height(6.dp))
                        Row(horizontalArrangement = Arrangement.spacedBy(14.dp)) {
                            Legend("Solar", Pal.solar)
                            if (src.showHome) Legend("Home", Pal.home)
                        }
                    }
                }
            }
        }
        // no per-panel data on this PVS (a central inverter): the day ends with its curve (Sources)
        if (src.showPanels) item {
            Card(colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.surfaceContainer)) {
                Column(Modifier.padding(16.dp)) {
                    Text("Each panel", style = MaterialTheme.typography.titleMedium, fontWeight = FontWeight.SemiBold)
                    Text(
                        if (sel == null) "One line per panel. Tap a line, a panel on the roof or in the list to pick it out."
                        else panelLine(sel, d.start),
                        style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant,
                    )
                    Spacer(Modifier.height(10.dp))
                    if (d.panels.any { it.curve.isNotEmpty() }) PanelCurves(d.panels, d.start, selected, onSelect = { toggle(it) })
                    else Text("No panel reports stored for this day.", style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
                }
            }
        }
        if (src.showPanels && roof.isNotEmpty()) {
            item {
                Card(colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.surfaceContainer)) {
                    Column(Modifier.padding(16.dp)) {
                        Text("On the roof", style = MaterialTheme.typography.titleMedium, fontWeight = FontWeight.SemiBold)
                        Text("Brighter = more energy this day.", style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
                        Spacer(Modifier.height(12.dp))
                        val drawing = d.map
                        if (drawing != null) RoofDrawing(drawing, d.panels.map { RoofPanel(it.serial, it.kwh, it.kwh != null) }, selected, d.groups) { toggle(it) }
                        else RoofMap(roof, selected, d.groups) { toggle(it) }
                    }
                }
            }
        }
        if (src.showPanels) item { Text("Energy per panel, best first", style = MaterialTheme.typography.titleSmall, modifier = Modifier.padding(top = 4.dp)) }
        if (src.showPanels) items(withData.size) { i ->
            val p = withData[i]
            val m = median[p.serial]
            val vsMedian = if (m != null && m > 0.05 && p.kwh != null) p.kwh / m else null
            Row(
                Modifier.fillMaxWidth().clip(RoundedCornerShape(10.dp))
                    .background(if (p.serial == selected) MaterialTheme.colorScheme.surfaceContainerHigh else MaterialTheme.colorScheme.surface)
                    .clickable { toggle(p.serial) }.padding(horizontal = 8.dp, vertical = 6.dp),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                Text(shortSerial(p.serial), style = MaterialTheme.typography.bodyMedium, modifier = Modifier.width(70.dp))
                Box(Modifier.weight(1f).height(8.dp).clip(RoundedCornerShape(4.dp)).background(MaterialTheme.colorScheme.surfaceContainerHigh)) {
                    Box(Modifier.fillMaxWidth(((p.kwh ?: 0.0) / maxKwh).toFloat().coerceIn(0f, 1f)).height(8.dp).background(Pal.solar))
                }
                Text(p.kwh?.let { num(it, 2) + " kWh" } ?: "–", style = MaterialTheme.typography.bodyMedium, textAlign = TextAlign.End, modifier = Modifier.width(80.dp))
                Text(
                    vsMedian?.let { pct(it) } ?: "",
                    style = MaterialTheme.typography.labelSmall, textAlign = TextAlign.End, modifier = Modifier.width(44.dp),
                    color = if (vsMedian != null && vsMedian < 0.85) Pal.warning else MaterialTheme.colorScheme.onSurfaceVariant,
                )
            }
        }
        if (src.showPanels && without.isNotEmpty()) {
            item {
                Text(
                    "No data this day: " + without.joinToString { shortSerial(it.serial) } + ".",
                    style = MaterialTheme.typography.bodySmall, color = Pal.critical,
                )
            }
        }
        if (src.showPanels) item {
            Text(
                "The % compares each panel with the middle one that day.",
                style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
        }
    }
}

/** "Panel 000012: 1.84 kWh, peak 312 W at 12:40" */
private fun panelLine(p: PanelDay, dayStart: Long): String {
    val peak = p.curve.maxByOrNull { it.kw }
    val at = peak?.let { (it.t - dayStart + 300).coerceIn(0, 86399) }
    return "Panel ${shortSerial(p.serial)}: " + (p.kwh?.let { "${num(it, 2)} kWh" } ?: "no data") +
        (if (peak != null && at != null && peak.kw > 0) ", peak ${num(peak.kw * 1000, 0)} W at %d:%02d".format(at / 3600, at % 3600 / 60) else "") +
        ". Tap it again to see all."
}
