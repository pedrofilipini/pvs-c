package org.pvsc.solar.ui

import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.background
import androidx.compose.foundation.text.BasicText
import androidx.compose.foundation.text.TextAutoSize
import androidx.compose.foundation.layout.IntrinsicSize
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Card
import androidx.compose.material3.CardDefaults
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.material3.VerticalDivider
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import org.pvsc.solar.data.Alert
import org.pvsc.solar.data.Money
import org.pvsc.solar.data.Summary
import kotlin.math.abs

@Composable
fun NowScreen(s: Summary, contentPadding: PaddingValues, onPanels: () -> Unit) {
    LazyColumn(
        contentPadding = PaddingValues(
            start = 16.dp, end = 16.dp,
            top = contentPadding.calculateTopPadding() + 4.dp,
            bottom = contentPadding.calculateBottomPadding() + 16.dp,
        ),
        verticalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        items(s.alerts.size) { AlertCard(s.alerts[it]) }
        item { HeroCard(s) }
        // what this PVS can't measure is left out (Sources): home and grid, the panels
        if (s.sources.showHome) item { FlowRow(s) }
        if (s.onlyLive) {                          // read from the PVS itself: it knows nothing else
            if (s.panels.isNotEmpty()) item { PanelsCard(s, onPanels) }
            item { OnlyLiveCard(s) }
            return@LazyColumn
        }
        item { TodayCard(s) }
        if (s.sources.showPanels) item { PanelsCard(s, onPanels) }
        item { TotalsCard(s) }
        s.money?.takeIf { it.on }?.let { m -> item { MoneyCard(m) } }
    }
}

@Composable
fun AlertCard(a: Alert) {
    val c = levelColor(a.level)
    Card(Modifier.fillMaxWidth(), colors = CardDefaults.cardColors(containerColor = c.copy(alpha = 0.12f))) {
        Row(Modifier.padding(14.dp)) {
            Box(Modifier.padding(top = 5.dp).size(10.dp).clip(CircleShape).background(c))
            Spacer(Modifier.width(12.dp))
            Column {
                Text(a.title, style = MaterialTheme.typography.titleSmall, fontWeight = FontWeight.SemiBold)
                if (a.detail.isNotBlank()) {
                    Spacer(Modifier.height(2.dp))
                    Text(a.detail, style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
                }
            }
        }
    }
}

@Composable
private fun HeroCard(s: Summary) {
    val solar = s.live?.solarKw
    Card(colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.primaryContainer)) {
        Column(Modifier.padding(20.dp)) {
            Text("Solar right now", style = MaterialTheme.typography.labelLarge, color = MaterialTheme.colorScheme.onPrimaryContainer)
            Row(verticalAlignment = Alignment.Bottom) {
                Text(kw(solar), fontSize = 56.sp, fontWeight = FontWeight.SemiBold, color = MaterialTheme.colorScheme.onPrimaryContainer, lineHeight = 60.sp)
                Text(" kW", style = MaterialTheme.typography.headlineSmall, color = MaterialTheme.colorScheme.onPrimaryContainer, modifier = Modifier.padding(bottom = 8.dp))
            }
            val cap = s.capacityKw
            if (cap != null && cap > 0 && solar != null) {
                val frac = (solar / cap).coerceIn(0.0, 1.0)
                Spacer(Modifier.height(8.dp))
                // one rounded track with the production drawn on top of it (Material's progress bar
                // draws them as two separate pieces with a notch where they meet)
                Box(
                    Modifier.fillMaxWidth().height(8.dp).clip(RoundedCornerShape(4.dp))
                        .background(MaterialTheme.colorScheme.onPrimaryContainer.copy(alpha = 0.12f)),
                ) {
                    if (frac > 0) Box(Modifier.fillMaxWidth(frac.toFloat()).fillMaxHeight().clip(RoundedCornerShape(4.dp)).background(Pal.solar))
                }
                Spacer(Modifier.height(4.dp))
                Text("${pct(frac)} of your system's ${kw(cap)} kW", style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onPrimaryContainer.copy(alpha = 0.8f))
            }
            Spacer(Modifier.height(12.dp))
            Text(headline(s.live, s.sources), style = MaterialTheme.typography.bodyLarge, color = MaterialTheme.colorScheme.onPrimaryContainer)
        }
    }
}

/** All that the PVS itself adds to the values right now: solar's counter. */
@Composable
private fun OnlyLiveCard(s: Summary) {
    Card(colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.surfaceContainer)) {
        Row(Modifier.fillMaxWidth().padding(horizontal = 16.dp, vertical = 14.dp)) { TotalColumn("Solar produced since install", s.lifetimeSolarKwh, Modifier.weight(1f)) }
    }
}

@Composable
private fun FlowRow(s: Summary) {
    val measured = homeMeasured(s.live)
    val g = s.live?.gridKw
    Row(horizontalArrangement = Arrangement.spacedBy(12.dp)) {
        if (measured) StatTile("Home is using", kw(s.live?.homeKw) + " kW", Pal.home, Modifier.weight(1f))
        else StatTile("Home is using", "–", Pal.home, Modifier.weight(1f), sub = "not measured")
        when {
            !measured -> StatTile("Grid", "–", MaterialTheme.colorScheme.outline, Modifier.weight(1f), sub = "needs a home-use meter")
            g == null -> StatTile("Grid", "–", MaterialTheme.colorScheme.outline, Modifier.weight(1f))
            g < -0.005 -> StatTile("Sending to grid", kw(-g) + " kW", Pal.export, Modifier.weight(1f))
            g > 0.005 -> StatTile("Buying from grid", kw(g) + " kW", Pal.import, Modifier.weight(1f))
            else -> StatTile("Grid", "0 kW", MaterialTheme.colorScheme.outline, Modifier.weight(1f))
        }
    }
}

@Composable
fun StatTile(label: String, value: String, accent: Color, modifier: Modifier = Modifier, sub: String? = null, small: Boolean = false) {
    Card(modifier, colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.surfaceContainer)) {
        Column(Modifier.padding(14.dp)) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                Box(Modifier.size(8.dp).clip(CircleShape).background(accent))
                Spacer(Modifier.width(6.dp))
                Text(label, style = MaterialTheme.typography.labelMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
            }
            Spacer(Modifier.height(4.dp))
            Text(value, style = if (small) MaterialTheme.typography.titleMedium else MaterialTheme.typography.titleLarge, fontWeight = FontWeight.SemiBold, maxLines = 1)
            if (sub != null) Text(sub, style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
        }
    }
}

@Composable
private fun TodayCard(s: Summary) {
    Card(colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.surfaceContainer)) {
        Column(Modifier.padding(16.dp)) {
            Text("Today", style = MaterialTheme.typography.titleMedium, fontWeight = FontWeight.SemiBold)
            Spacer(Modifier.height(10.dp))
            // two columns with a divider between them, each: label, big number, then a short
            // note in two lines (what, and compared with what), so the notes never run together
            Row(Modifier.fillMaxWidth().height(IntrinsicSize.Min)) {
                val note = MaterialTheme.typography.bodySmall
                val muted = MaterialTheme.colorScheme.onSurfaceVariant
                Column(Modifier.weight(1f).padding(end = 12.dp)) {
                    Text("Produced", style = MaterialTheme.typography.labelMedium, color = muted)
                    Text(kwh(s.today?.solarKwh), style = MaterialTheme.typography.headlineSmall, fontWeight = FontWeight.SemiBold)
                    vsYesterday(s)?.let { r ->
                        val d = r - 1
                        Spacer(Modifier.height(4.dp))
                        Text(
                            when {
                                abs(d) < 0.03 -> "About the same"
                                d > 0 -> "▲ ${pct(d)} more"
                                else -> "▼ ${pct(-d)} less"
                            },
                            style = note, fontWeight = FontWeight.Medium, color = MaterialTheme.colorScheme.onSurface,
                        )
                        Text("than yesterday by now", style = note, color = muted)
                    }
                }
                if (s.sources.showHome) VerticalDivider(color = MaterialTheme.colorScheme.outlineVariant)
                if (s.sources.showHome) Column(Modifier.weight(1f).padding(start = 16.dp)) {
                    Text("Home used", style = MaterialTheme.typography.labelMedium, color = muted)
                    val home = homeKwhMeasured(s.today?.solarKwh, s.today?.homeKwh)
                    Text(kwh(home), style = MaterialTheme.typography.headlineSmall, fontWeight = FontWeight.SemiBold)
                    if (home == null && s.today != null) Text("not measured", style = note, color = muted)
                    // net to grid, signed and coloured like the dashboard: + = more made than used (in
                    // solar's colour), − = more used than made (in the home's)
                    if (home != null) s.today?.gridKwh?.let { g ->
                        val net = -g
                        Spacer(Modifier.height(4.dp))
                        Text(
                            (if (abs(net) < 0.05) "" else if (net > 0) "+" else "−") + kwh(abs(net)),
                            style = note, fontWeight = FontWeight.SemiBold,
                            color = if (abs(net) < 0.05) MaterialTheme.colorScheme.onSurface else if (net > 0) Pal.solar else Pal.home,
                        )
                        Text("net to grid", style = note, color = muted)
                    }
                }
            }
            Spacer(Modifier.height(12.dp))
            DayChart(s.curveToday, s.todayStart, s.curveYesterday, s.yesterdayStart, s.now)
            Spacer(Modifier.height(6.dp))
            Row(horizontalArrangement = Arrangement.spacedBy(14.dp)) {
                Legend("Solar", Pal.solar)
                if (s.sources.showHome) Legend("Home", Pal.home)
                Legend("Solar yesterday", Pal.solar.copy(alpha = 0.55f), dashed = true)
            }
        }
    }
}

@Composable
fun Legend(text: String, color: Color, dashed: Boolean = false) {
    Row(verticalAlignment = Alignment.CenterVertically) {
        if (dashed) Row { repeat(2) { Box(Modifier.padding(end = 2.dp).size(5.dp, 2.dp).background(color)) } }
        else Box(Modifier.size(12.dp, 3.dp).clip(RoundedCornerShape(2.dp)).background(color))
        Spacer(Modifier.width(5.dp))
        Text(text, style = MaterialTheme.typography.labelSmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
    }
}

@Composable
private fun PanelsCard(s: Summary, onPanels: () -> Unit) {
    val all = s.panelsExpected
    val ok = s.panelsReporting
    val quiet = s.onlyLive && ok == 0        // night: without pvsapp nothing says whether it is
    Card(
        Modifier.fillMaxWidth().clickable(onClick = onPanels),
        colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.surfaceContainer),
    ) {
        Row(Modifier.padding(16.dp), verticalAlignment = Alignment.CenterVertically) {
            Column(Modifier.weight(1f)) {
                Text("Panels", style = MaterialTheme.typography.labelMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
                Text(
                    // the PVS itself doesn't list a dead panel: never "all"
                    if (ok >= all) (if (s.onlyLive) "$all reporting" else "All $all reporting") else if (quiet) "Not producing" else "$ok of $all reporting",
                    style = MaterialTheme.typography.titleMedium, fontWeight = FontWeight.SemiBold,
                    color = if (ok >= all || quiet) MaterialTheme.colorScheme.onSurface else Pal.warning,
                )
            }
            // one dot per panel: amber = reporting, outlined red = silent
            Row(horizontalArrangement = Arrangement.spacedBy(3.dp)) {
                repeat(all.coerceAtMost(40)) { i ->
                    Box(
                        Modifier.size(8.dp).clip(CircleShape)
                            .background(if (i < ok) Pal.solar else if (quiet) MaterialTheme.colorScheme.outlineVariant else Pal.critical.copy(alpha = 0.7f)),
                    )
                }
            }
            Text("  ›", style = MaterialTheme.typography.titleLarge, color = MaterialTheme.colorScheme.onSurfaceVariant)
        }
    }
}

/**
 * Solar produced this month, this year and since install, as one card of three equal columns:
 * the label on one line, the number in large type, and its unit (kWh or MWh) under it, so every
 * column has the same shape whatever the size of the number.
 */
@Composable
private fun TotalsCard(s: Summary) {
    Card(colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.surfaceContainer)) {
        Column(Modifier.padding(start = 16.dp, end = 16.dp, top = 14.dp, bottom = 14.dp)) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                Box(Modifier.size(8.dp).clip(CircleShape).background(Pal.solar))
                Spacer(Modifier.width(6.dp))
                Text("Solar produced", style = MaterialTheme.typography.labelMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
            }
            Spacer(Modifier.height(10.dp))
            Row(Modifier.fillMaxWidth().height(IntrinsicSize.Min)) {
                TotalColumn("This month", s.thisMonth?.solarKwh, Modifier.weight(1f))
                VerticalDivider(Modifier.padding(horizontal = 8.dp), color = MaterialTheme.colorScheme.outlineVariant)
                TotalColumn("This year", s.thisYear?.solarKwh, Modifier.weight(1f))
                VerticalDivider(Modifier.padding(horizontal = 8.dp), color = MaterialTheme.colorScheme.outlineVariant)
                TotalColumn("Since install", s.lifetimeSolarKwh, Modifier.weight(1f))
            }
        }
    }
}

/** What the solar is worth, shaped like [TotalsCard], and the estimated bill when pvsapp has a price list. */
@Composable
fun MoneyCard(m: Money) {
    Card(colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.surfaceContainer)) {
        Column(Modifier.fillMaxWidth().padding(horizontal = 16.dp, vertical = 14.dp)) {
            val small = MaterialTheme.typography.bodySmall
            val muted = MaterialTheme.colorScheme.onSurfaceVariant
            Row(verticalAlignment = Alignment.CenterVertically) {
                Box(Modifier.size(8.dp).clip(CircleShape).background(Pal.solar))
                Spacer(Modifier.width(6.dp))
                Text("What your solar is worth", style = MaterialTheme.typography.labelMedium, color = muted)
            }
            Spacer(Modifier.height(10.dp))
            Row(Modifier.fillMaxWidth().height(IntrinsicSize.Min)) {
                NumberColumn("Today", usd(m.today), null, Modifier.weight(1f))
                VerticalDivider(Modifier.padding(horizontal = 8.dp), color = MaterialTheme.colorScheme.outlineVariant)
                NumberColumn("This month", usd(m.thisMonth), null, Modifier.weight(1f))
                VerticalDivider(Modifier.padding(horizontal = 8.dp), color = MaterialTheme.colorScheme.outlineVariant)
                NumberColumn("This year", usd(m.thisYear), null, Modifier.weight(1f))
            }
            Spacer(Modifier.height(8.dp))
            if (m.total != null) Text("${usd(m.total)} all together", style = small, color = muted)
            m.bill?.let { b ->
                Spacer(Modifier.height(10.dp))
                Text("Bill so far this month: about ${usd(b.bill)}", style = MaterialTheme.typography.bodyMedium, fontWeight = FontWeight.SemiBold)
                Text(
                    "${usd(b.charges)} in charges, ${usd(b.credit)} solar credit, before taxes" +
                        if (b.carry >= 0.005) ". ${usd(b.carry)} of credit is left for later months." else "",
                    style = small, color = muted,
                )
            }
        }
    }
}

@Composable
private fun TotalColumn(label: String, value: Double?, modifier: Modifier) =
    kwhParts(value).let { (n, unit) -> NumberColumn(label, n, unit, modifier) }

@Composable
private fun NumberColumn(label: String, n: String, unit: String?, modifier: Modifier) {
    Column(modifier) {
        Text(label, style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant, maxLines = 1, overflow = TextOverflow.Ellipsis)
        BasicText(
            n,
            style = MaterialTheme.typography.titleLarge.copy(fontWeight = FontWeight.SemiBold, color = MaterialTheme.colorScheme.onSurface),
            maxLines = 1,
            autoSize = TextAutoSize.StepBased(minFontSize = 13.sp, maxFontSize = MaterialTheme.typography.titleLarge.fontSize),
        )
        if (unit != null) Text(unit, style = MaterialTheme.typography.labelMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
    }
}
