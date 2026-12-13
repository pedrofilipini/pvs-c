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
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.KeyboardArrowLeft
import androidx.compose.material.icons.automirrored.filled.KeyboardArrowRight
import androidx.compose.material.icons.filled.DateRange
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Card
import androidx.compose.material3.CardDefaults
import androidx.compose.material3.DatePicker
import androidx.compose.material3.DatePickerDialog
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.SegmentedButton
import androidx.compose.material3.SegmentedButtonDefaults
import androidx.compose.material3.SelectableDates
import androidx.compose.material3.SingleChoiceSegmentedButtonRow
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.rememberDatePickerState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import org.pvsc.solar.data.Sources
import org.pvsc.solar.data.History
import org.pvsc.solar.data.Period
import java.time.Instant
import java.time.LocalDate
import java.time.YearMonth
import java.time.ZoneOffset
import java.time.format.DateTimeFormatter
import java.time.format.TextStyle
import java.util.Locale

private enum class Range(val label: String, val bars: Int) { Days("Days", 30), Months("Months", 24), Years("Years", 50) }

/**
 * Days and months are counted as plain numbers so the range arithmetic is the same for both:
 * a day is its epoch day, a month is year * 12 + (month - 1).
 */
private fun dayIdx(key: String): Long? = runCatching { LocalDate.parse(key).toEpochDay() }.getOrNull()
private fun dayKey(i: Long): String = LocalDate.ofEpochDay(i).toString()
private fun monthIdx(key: String): Long? = runCatching { YearMonth.parse(key).let { it.year * 12L + it.monthValue - 1 } }.getOrNull()
private fun monthKey(i: Long): String = YearMonth.of((i / 12).toInt(), (i % 12).toInt() + 1).toString()

/**
 * The range shown: [n] periods ending on [anchor] ("end"), or up to [n] starting on it
 * ("start", cut at the newest data so no empty future periods are drawn).
 */
private data class Window(val first: Long, val last: Long)

private fun window(anchor: Long?, fromStart: Boolean, n: Int, earliest: Long, latest: Long): Window {
    val a = (anchor ?: latest).coerceIn(earliest, latest)
    return if (fromStart) Window(a, minOf(a + n - 1, latest)) else Window(a - n + 1, a)
}

@Composable
fun HistoryScreen(h: History?, problem: String?, contentPadding: PaddingValues, onOpenDay: (String) -> Unit = {}, src: Sources = Sources()) {
    var range by rememberSaveable { mutableStateOf(Range.Days) }
    var selKey by rememberSaveable { mutableStateOf<String?>(null) }
    // the chosen range for days and for months: an anchor key and whether it is the first or the last period
    var dayAnchor by rememberSaveable { mutableStateOf<String?>(null) }
    var dayFromStart by rememberSaveable { mutableStateOf(false) }
    var monthAnchor by rememberSaveable { mutableStateOf<String?>(null) }
    var monthFromStart by rememberSaveable { mutableStateOf(false) }
    var picking by rememberSaveable { mutableStateOf(false) }

    if (h == null) {
        Box(Modifier.fillMaxSize().padding(contentPadding).padding(24.dp), contentAlignment = Alignment.Center) {
            Text(problem ?: "Loading history…", textAlign = TextAlign.Center, color = MaterialTheme.colorScheme.onSurfaceVariant)
        }
        return
    }

    val today = LocalDate.now()
    val dEarliest = h.days.firstOrNull()?.key?.let(::dayIdx) ?: today.toEpochDay()
    val dLatest = h.days.lastOrNull()?.key?.let(::dayIdx) ?: today.toEpochDay()
    val mEarliest = h.months.firstOrNull()?.key?.let(::monthIdx) ?: monthIdx(YearMonth.now().toString())!!
    val mLatest = h.months.lastOrNull()?.key?.let(::monthIdx) ?: mEarliest

    val win: Window? = when (range) {
        Range.Days -> window(dayAnchor?.let(::dayIdx), dayFromStart, range.bars, dEarliest, dLatest)
        Range.Months -> window(monthAnchor?.let(::monthIdx), monthFromStart, range.bars, mEarliest, mLatest)
        Range.Years -> null
    }
    val periods: List<Period> = when (range) {
        Range.Days -> h.days.associateBy { it.key }.let { by -> (win!!.first..win.last).map { dayKey(it).let { k -> by[k] ?: Period(k, null, null) } } }
        Range.Months -> h.months.associateBy { it.key }.let { by -> (win!!.first..win.last).map { monthKey(it).let { k -> by[k] ?: Period(k, null, null) } } }
        Range.Years -> h.years.takeLast(range.bars)
    }
    val latestIdx = if (range == Range.Days) dLatest else mLatest
    val isNewest = win == null || win.last == latestIdx
    val selIdx = periods.indexOfFirst { it.key == selKey }.takeIf { it >= 0 }
        ?: periods.indexOfLast { it.solarKwh != null }.takeIf { it >= 0 } ?: periods.lastIndex.takeIf { it >= 0 }
    val sel = selIdx?.let { periods[it] }
    val best = periods.maxByOrNull { it.solarKwh ?: -1.0 }

    fun show(anchor: Long, fromStart: Boolean) {
        when (range) {
            Range.Days -> { dayAnchor = dayKey(anchor); dayFromStart = fromStart }
            Range.Months -> { monthAnchor = monthKey(anchor); monthFromStart = fromStart }
            Range.Years -> {}
        }
        selKey = null
    }

    LazyColumn(
        contentPadding = PaddingValues(
            start = 16.dp, end = 16.dp,
            top = contentPadding.calculateTopPadding() + 4.dp,
            bottom = contentPadding.calculateBottomPadding() + 16.dp,
        ),
        verticalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        item {
            SingleChoiceSegmentedButtonRow(Modifier.fillMaxWidth()) {
                Range.entries.forEachIndexed { i, r ->
                    SegmentedButton(
                        selected = range == r,
                        onClick = { range = r; selKey = null },
                        shape = SegmentedButtonDefaults.itemShape(i, Range.entries.size),
                    ) { Text(r.label) }
                }
            }
        }
        if (win != null) {
            item {
                val earliest = if (range == Range.Days) dEarliest else mEarliest
                val n = range.bars
                RangeBar(
                    label = rangeLabel(range, win),
                    canBack = win.first > earliest,
                    canForward = win.last < latestIdx,
                    onBack = { show(win.first - 1, fromStart = false) },
                    onForward = {
                        // the next periods; once they reach the newest data, the usual "latest" view
                        if (win.last + n >= latestIdx) show(latestIdx, fromStart = false) else show(win.last + 1, fromStart = true)
                    },
                    onPick = { picking = true },
                )
            }
        }
        item {
            Card(colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.surfaceContainer)) {
                Column(Modifier.padding(16.dp)) {
                    if (sel != null) SelectedPeriod(sel, soFar = isNewest && selIdx == periods.lastIndex && range != Range.Years, showHome = src.showHome)
                    if (sel != null && range == Range.Days && sel.solarKwh != null) {
                        Spacer(Modifier.height(10.dp))
                        FilledTonalButton(onClick = { onOpenDay(sel.key) }) { Text(if (src.showPanels) "Each panel on this day  ›" else "This day in detail  ›") }
                    }
                    Spacer(Modifier.height(12.dp))
                    BarChart(periods, selIdx, onSelect = { selKey = periods[it].key })
                    Spacer(Modifier.height(6.dp))
                    Row(horizontalArrangement = Arrangement.spacedBy(14.dp)) {
                        Legend("Solar produced", Pal.solar)
                        if (src.showHome) Legend("Home used", Pal.home)
                    }
                    Text(
                        if (range == Range.Days) "Tap a bar to see its numbers, or a day in the list to see " + (if (src.showPanels) "each panel." else "it in detail.")
                        else "Tap a bar to see its numbers.",
                        style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant, modifier = Modifier.padding(top = 4.dp),
                    )
                }
            }
        }
        if (periods.isNotEmpty()) {
            item {
                Text(
                    if (win == null) "Every year" else rangeLabel(range, win),
                    style = MaterialTheme.typography.titleSmall, modifier = Modifier.padding(top = 4.dp),
                )
            }
            val maxSolar = (periods.maxOfOrNull { it.solarKwh ?: 0.0 } ?: 0.0).coerceAtLeast(0.001)
            val rows = periods.reversed().filter { it.solarKwh != null || it.homeKwh != null }   // periods without data stay gaps in the chart only
            items(rows.size) { i ->
                val p = rows[i]
                PeriodRow(p, maxSolar, isBest = p == best && periods.size > 2, selected = p.key == sel?.key, opens = range == Range.Days) {
                    if (range == Range.Days) onOpenDay(p.key) else selKey = p.key
                }
            }
        }
    }

    if (picking && win != null) {
        if (range == Range.Days) DayRangePicker(win, dEarliest, dLatest, dayFromStart, onDismiss = { picking = false }) { idx, fromStart ->
            show(idx, fromStart); picking = false
        }
        else MonthRangePicker(win, mEarliest, mLatest, monthFromStart, onDismiss = { picking = false }) { idx, fromStart ->
            show(idx, fromStart); picking = false
        }
    }
}

private val dayRangeFmt = DateTimeFormatter.ofPattern("d MMM", Locale.getDefault())
private val dayRangeYearFmt = DateTimeFormatter.ofPattern("d MMM yyyy", Locale.getDefault())
private val monthRangeFmt = DateTimeFormatter.ofPattern("MMM yyyy", Locale.getDefault())

/** "20 May – 18 Jun 2026", "Jan 2025 – Dec 2026" */
private fun rangeLabel(range: Range, w: Window): String = when (range) {
    Range.Days -> {
        val a = LocalDate.ofEpochDay(w.first)
        val b = LocalDate.ofEpochDay(w.last)
        (if (a.year == b.year) a.format(dayRangeFmt) else a.format(dayRangeYearFmt)) + " – " + b.format(dayRangeYearFmt)
    }
    Range.Months -> YearMonth.parse(monthKey(w.first)).format(monthRangeFmt) + " – " + YearMonth.parse(monthKey(w.last)).format(monthRangeFmt)
    Range.Years -> ""
}

/** ‹  20 May – 18 Jun 2026 📅  ›: step back or forward a whole range, or tap the dates to choose. */
@Composable
private fun RangeBar(label: String, canBack: Boolean, canForward: Boolean, onBack: () -> Unit, onForward: () -> Unit, onPick: () -> Unit) {
    Row(
        Modifier.fillMaxWidth().clip(RoundedCornerShape(14.dp)).background(MaterialTheme.colorScheme.surfaceContainer),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        IconButton(onClick = onBack, enabled = canBack) { Icon(Icons.AutoMirrored.Filled.KeyboardArrowLeft, contentDescription = "Earlier") }
        Row(
            Modifier.weight(1f).clip(RoundedCornerShape(10.dp)).clickable(onClick = onPick).padding(vertical = 10.dp),
            horizontalArrangement = Arrangement.Center, verticalAlignment = Alignment.CenterVertically,
        ) {
            Icon(Icons.Filled.DateRange, contentDescription = null, modifier = Modifier.size(18.dp), tint = Pal.solar)
            Spacer(Modifier.width(8.dp))
            Text(label, style = MaterialTheme.typography.titleSmall, fontWeight = FontWeight.SemiBold)
        }
        IconButton(onClick = onForward, enabled = canForward) { Icon(Icons.AutoMirrored.Filled.KeyboardArrowRight, contentDescription = "Later") }
    }
}

/** "Starts on" / "Ends on": what the date chosen in the picker means. */
@Composable
private fun StartOrEnd(fromStart: Boolean, what: String, onChange: (Boolean) -> Unit) {
    SingleChoiceSegmentedButtonRow(Modifier.fillMaxWidth()) {
        SegmentedButton(selected = fromStart, onClick = { onChange(true) }, shape = SegmentedButtonDefaults.itemShape(0, 2)) { Text("First $what") }
        SegmentedButton(selected = !fromStart, onClick = { onChange(false) }, shape = SegmentedButtonDefaults.itemShape(1, 2)) { Text("Last $what") }
    }
}

@OptIn(ExperimentalMaterial3Api::class)
@Composable
private fun DayRangePicker(w: Window, earliest: Long, latest: Long, wasFromStart: Boolean, onDismiss: () -> Unit, onPick: (Long, Boolean) -> Unit) {
    var fromStart by remember { mutableStateOf(wasFromStart) }
    val ms = { day: Long -> day * 86_400_000L }
    val state = rememberDatePickerState(
        initialSelectedDateMillis = ms(if (fromStart) w.first else w.last),
        yearRange = LocalDate.ofEpochDay(earliest).year..LocalDate.ofEpochDay(latest).year,
        selectableDates = object : SelectableDates {
            override fun isSelectableDate(utcTimeMillis: Long) = Math.floorDiv(utcTimeMillis, 86_400_000L) in earliest..latest
        },
    )
    DatePickerDialog(
        onDismissRequest = onDismiss,
        confirmButton = {
            TextButton(onClick = { state.selectedDateMillis?.let { onPick(Math.floorDiv(it, 86_400_000L), fromStart) } }, enabled = state.selectedDateMillis != null) { Text("Show") }
        },
        dismissButton = { TextButton(onClick = onDismiss) { Text("Cancel") } },
    ) {
        Column {
            Text("Show 30 days", style = MaterialTheme.typography.titleMedium, fontWeight = FontWeight.SemiBold, modifier = Modifier.padding(start = 24.dp, end = 24.dp, top = 20.dp))
            Text(
                if (fromStart) "Pick the first day: the 30 days from it are shown." else "Pick the last day: the 30 days up to it are shown.",
                style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant,
                modifier = Modifier.padding(start = 24.dp, end = 24.dp, top = 4.dp, bottom = 10.dp),
            )
            Box(Modifier.padding(horizontal = 24.dp)) { StartOrEnd(fromStart, "day") { fromStart = it } }
            DatePicker(state, title = null, headline = null, showModeToggle = false)
        }
    }
}

/** Months have no system picker: a year with ‹ › and its twelve months. */
@Composable
private fun MonthRangePicker(w: Window, earliest: Long, latest: Long, wasFromStart: Boolean, onDismiss: () -> Unit, onPick: (Long, Boolean) -> Unit) {
    var fromStart by remember { mutableStateOf(wasFromStart) }
    var picked by remember { mutableStateOf(if (wasFromStart) w.first else w.last) }
    var year by remember { mutableIntStateOf((picked / 12).toInt()) }
    AlertDialog(
        onDismissRequest = onDismiss,
        confirmButton = { TextButton(onClick = { onPick(picked, fromStart) }) { Text("Show") } },
        dismissButton = { TextButton(onClick = onDismiss) { Text("Cancel") } },
        title = { Text("Show 24 months") },
        text = {
            Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
                Text(
                    if (fromStart) "Pick the first month: the 24 months from it are shown." else "Pick the last month: the 24 months up to it are shown.",
                    style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
                StartOrEnd(fromStart, "month") { fromStart = it }
                Row(verticalAlignment = Alignment.CenterVertically) {
                    IconButton(onClick = { year-- }, enabled = year > earliest / 12) { Icon(Icons.AutoMirrored.Filled.KeyboardArrowLeft, contentDescription = "Previous year") }
                    Text("$year", style = MaterialTheme.typography.titleMedium, fontWeight = FontWeight.SemiBold, textAlign = TextAlign.Center, modifier = Modifier.weight(1f))
                    IconButton(onClick = { year++ }, enabled = year < latest / 12) { Icon(Icons.AutoMirrored.Filled.KeyboardArrowRight, contentDescription = "Next year") }
                }
                for (r in 0 until 3) {
                    Row(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                        for (c in 0 until 4) {
                            val m = r * 4 + c
                            val idx = year * 12L + m
                            val ok = idx in earliest..latest
                            val isSel = idx == picked
                            Box(
                                Modifier.weight(1f).clip(RoundedCornerShape(10.dp))
                                    .background(if (isSel) Pal.solar else MaterialTheme.colorScheme.surfaceContainerHigh)
                                    .clickable(enabled = ok) { picked = idx }.padding(vertical = 10.dp),
                                contentAlignment = Alignment.Center,
                            ) {
                                Text(
                                    java.time.Month.of(m + 1).getDisplayName(TextStyle.SHORT, Locale.getDefault()),
                                    style = MaterialTheme.typography.labelLarge,
                                    color = when {
                                        isSel -> androidx.compose.ui.graphics.Color(0xFF1C1917)
                                        ok -> MaterialTheme.colorScheme.onSurface
                                        else -> MaterialTheme.colorScheme.onSurface.copy(alpha = 0.3f)
                                    },
                                )
                            }
                        }
                    }
                }
            }
        },
    )
}

@Composable
private fun SelectedPeriod(p: Period, soFar: Boolean, showHome: Boolean = true) {
    Text(periodLabel(p.key) + if (soFar) " (so far)" else "", style = MaterialTheme.typography.labelLarge, color = MaterialTheme.colorScheme.onSurfaceVariant)
    Row(verticalAlignment = Alignment.Bottom) {
        Text(kwh(p.solarKwh), style = MaterialTheme.typography.headlineMedium, fontWeight = FontWeight.SemiBold)
        Text("  produced", style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant, modifier = Modifier.padding(bottom = 4.dp))
    }
    val g = p.gridKwh
    val line = when {
        p.solarKwh == null && p.homeKwh == null -> "No data: the collector wasn't running"
        !showHome -> return   // this PVS doesn't measure home use (Sources)
        p.homeKwh == null -> "Home use not recorded for this period"
        g == null -> "Home used ${kwh(p.homeKwh)}"
        g < 0 -> "Home used ${kwh(p.homeKwh)} · ${kwh(-g)} more produced than used"
        else -> "Home used ${kwh(p.homeKwh)} · ${kwh(g)} bought from the grid"
    }
    Text(line, style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
}

@Composable
private fun PeriodRow(p: Period, maxSolar: Double, isBest: Boolean, selected: Boolean, opens: Boolean, onClick: () -> Unit) {
    Row(
        Modifier.fillMaxWidth().clip(RoundedCornerShape(10.dp))
            .background(if (selected) MaterialTheme.colorScheme.surfaceContainerHigh else MaterialTheme.colorScheme.surface)
            .clickable(onClick = onClick).padding(horizontal = 10.dp, vertical = 8.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Column(Modifier.weight(0.42f)) {
            Text(periodLabel(p.key), style = MaterialTheme.typography.bodyMedium)
            if (isBest) Text("Best", style = MaterialTheme.typography.labelSmall, color = Pal.solar, fontWeight = FontWeight.SemiBold)
        }
        Box(Modifier.weight(0.33f).height(8.dp).clip(RoundedCornerShape(4.dp)).background(MaterialTheme.colorScheme.surfaceContainerHigh)) {
            Box(Modifier.fillMaxWidth(((p.solarKwh ?: 0.0) / maxSolar).toFloat().coerceIn(0f, 1f)).height(8.dp).background(Pal.solar))
        }
        Text(kwh(p.solarKwh), style = MaterialTheme.typography.bodyMedium, fontWeight = FontWeight.Medium, textAlign = TextAlign.End, modifier = Modifier.weight(0.25f))
        if (opens) Text("  ›", style = MaterialTheme.typography.titleMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
    }
}

@Suppress("unused")
private fun utcDay(ms: Long): LocalDate = Instant.ofEpochMilli(ms).atZone(ZoneOffset.UTC).toLocalDate()
