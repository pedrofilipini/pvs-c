package org.pvsc.solar.ui

import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.lerp
import androidx.compose.ui.graphics.luminance
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import org.pvsc.solar.data.PanelGroups
import org.pvsc.solar.data.PanelMap
import org.pvsc.solar.data.groupStat
import kotlin.math.abs
import kotlin.math.cos
import kotlin.math.min
import kotlin.math.sin

/** What the roof map shows for one panel: its energy for the day shown, and whether it reported. */
data class RoofPanel(val serial: String, val kwh: Double?, val reporting: Boolean)

/** A roof position: the panel there (null = configured but not matched to any panel). */
data class RoofSpot(val row: Int, val col: Int, val panel: RoofPanel?)

/**
 * The dashboard's panel_layout: rows separated by "/", positions by spaces, each position the
 * last digits of a serial number, "-" for an empty spot.
 */
fun roofRows(layout: String, panels: List<RoofPanel>): List<List<RoofSpot?>> =
    layout.split('/').map { it.trim() }.filter { it.isNotEmpty() }.mapIndexed { r, row ->
        row.split(Regex("\\s+")).mapIndexed { c, tok ->
            if (tok == "-") null else RoofSpot(r, c, panels.firstOrNull { it.serial.endsWith(tok) })
        }
    }

/** The roof, each panel coloured by its energy (brighter = more); silent panels outlined in red. */
@Composable
fun RoofMap(rows: List<List<RoofSpot?>>, selected: String?, groups: PanelGroups? = null, onTap: (String) -> Unit) {
    val maxKwh = rows.flatten().maxOfOrNull { it?.panel?.kwh ?: 0.0 }?.coerceAtLeast(0.001) ?: 0.001
    // each face of the roof against its own best panel, so a face with less sun isn't all pale
    val top = groupStat(groups, rows.flatten().mapNotNull { it?.panel }.map { it.serial to (it.kwh ?: 0.0) }) { l -> (l.maxOrNull() ?: 0.0).coerceAtLeast(0.001) }
    val cols = rows.maxOfOrNull { it.size } ?: 0
    rows.forEach { row ->
        Row(Modifier.fillMaxWidth().padding(vertical = 3.dp), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
            for (c in 0 until cols) {
                val spot = row.getOrNull(c)
                Box(Modifier.weight(1f).aspectRatio(0.62f)) {
                    if (spot != null) PanelTile(spot.panel, spot.panel?.let { top[it.serial] } ?: maxKwh, spot.panel != null && spot.panel.serial == selected) { spot.panel?.let { onTap(it.serial) } }
                }
            }
        }
    }
}

/**
 * The roof as it is laid out (pvsapp's panel_layout is a layout file): each panel at its place and
 * angle, coloured like [RoofMap]; the numbers stay upright.
 */
@Composable
fun RoofDrawing(map: PanelMap, panels: List<RoofPanel>, selected: String?, groups: PanelGroups? = null, onTap: (String) -> Unit) {
    val pw = map.w * 0.93
    val ph = map.h * 0.95
    var x0 = Double.MAX_VALUE; var y0 = Double.MAX_VALUE; var x1 = -Double.MAX_VALUE; var y1 = -Double.MAX_VALUE
    for (s in map.spots) {
        val a = Math.toRadians(s.rotation)
        val ex = abs(pw / 2 * cos(a)) + abs(ph / 2 * sin(a))
        val ey = abs(pw / 2 * sin(a)) + abs(ph / 2 * cos(a))
        x0 = min(x0, s.x - ex); x1 = maxOf(x1, s.x + ex); y0 = min(y0, s.y - ey); y1 = maxOf(y1, s.y + ey)
    }
    val bw = x1 - x0
    val bh = y1 - y0
    val maxKwh = panels.maxOfOrNull { it.kwh ?: 0.0 }?.coerceAtLeast(0.001) ?: 0.001
    val top = groupStat(groups, panels.map { it.serial to (it.kwh ?: 0.0) }) { l -> (l.maxOrNull() ?: 0.0).coerceAtLeast(0.001) }
    // no wider than a phone held upright, so it stays a sensible size in landscape and on tablets
    Box(Modifier.fillMaxWidth(), contentAlignment = Alignment.TopCenter) {
    BoxWithConstraints(Modifier.widthIn(max = 420.dp).fillMaxWidth().aspectRatio((bw / bh).toFloat().coerceIn(0.7f, 2.5f))) {
        val k = min(maxWidth.value / bw, maxHeight.value / bh)
        val ox = (maxWidth.value - bw * k) / 2
        val oy = (maxHeight.value - bh * k) / 2
        val shape = RoundedCornerShape((pw * k * 0.08).dp)
        // text sized to the panels (in dp, so it fits whatever the phone's width or font size)
        val unit = pw * k
        val dens = LocalDensity.current
        fun sz(v: Double) = with(dens) { v.dp.toSp() }
        val bigSp = sz(min(unit * 0.26, 15.0))
        val noDataSp = sz(min(unit / 4.6, 12.0))
        val smallSp = sz(min(unit * 0.19, 11.0))
        val base = MaterialTheme.colorScheme.surfaceContainerHigh
        for (s in map.spots) {
            val p = panels.firstOrNull { it.serial == s.serial }
            val silent = p == null || !p.reporting || p.kwh == null
            val bg = if (silent) base else lerp(base, Pal.solar, 0.25f + 0.75f * (p!!.kwh!! / (top[p.serial] ?: maxKwh)).toFloat().coerceIn(0f, 1f))
            val ink = if (silent) Pal.critical else if (bg.luminance() > 0.3f) Color(0xFF1C1917) else Color.White
            val edge = when {
                p != null && p.serial == selected -> Modifier.border(BorderStroke(3.dp, MaterialTheme.colorScheme.onSurface), shape)
                silent -> Modifier.border(BorderStroke(2.dp, Pal.critical), shape)
                else -> Modifier
            }
            Box(
                Modifier.offset((ox + (s.x - x0 - pw / 2) * k).dp, (oy + (s.y - y0 - ph / 2) * k).dp)
                    .size((pw * k).dp, (ph * k).dp)
                    .graphicsLayer { rotationZ = s.rotation.toFloat() }
                    .clip(shape).background(bg).then(edge)
                    .clickable(enabled = p != null) { onTap(s.serial) },
            )
            val lw = (pw + ph) * k * 0.6   // the label stays upright: room across a tilted panel
            Box(
                Modifier.offset((ox + (s.x - x0) * k - lw / 2).dp, (oy + (s.y - y0) * k - lw / 2).dp).size(lw.dp, lw.dp),
                contentAlignment = Alignment.Center,
            ) {
                Column(horizontalAlignment = Alignment.CenterHorizontally) {
                    Text(
                        if (silent) "No data" else num(p!!.kwh!!, 2),
                        style = MaterialTheme.typography.labelMedium.copy(fontSize = if (silent) noDataSp else bigSp, lineHeight = if (silent) noDataSp * 1.2f else bigSp * 1.2f),
                        color = ink, fontWeight = FontWeight.SemiBold, maxLines = 1, softWrap = false,
                    )
                    Text(
                        if (silent) shortSerial(s.serial).takeLast(4) else "kWh",
                        style = MaterialTheme.typography.labelSmall.copy(fontSize = smallSp, lineHeight = smallSp * 1.2f),
                        color = if (silent) MaterialTheme.colorScheme.onSurfaceVariant else ink.copy(alpha = 0.8f), maxLines = 1,
                    )
                }
            }
        }
    }
    }
}

@Composable
private fun PanelTile(p: RoofPanel?, maxKwh: Double, isSelected: Boolean, onClick: () -> Unit) {
    val shape = RoundedCornerShape(6.dp)
    val base = MaterialTheme.colorScheme.surfaceContainerHigh
    val sel = if (isSelected) Modifier.border(BorderStroke(3.dp, MaterialTheme.colorScheme.onSurface), shape) else Modifier
    if (p == null || !p.reporting || p.kwh == null) {
        Box(
            Modifier.fillMaxWidth().aspectRatio(0.62f).clip(shape).background(base)
                .border(BorderStroke(2.dp, Pal.critical), shape).then(sel).clickable(onClick = onClick),
            contentAlignment = Alignment.Center,
        ) {
            Column(horizontalAlignment = Alignment.CenterHorizontally) {
                Text("No data", style = MaterialTheme.typography.labelSmall, color = Pal.critical, fontWeight = FontWeight.SemiBold)
                if (p != null) Text(shortSerial(p.serial).takeLast(3), style = MaterialTheme.typography.labelSmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
            }
        }
        return
    }
    val frac = (p.kwh / maxKwh).toFloat().coerceIn(0f, 1f)
    val bg = lerp(base, Pal.solar, 0.25f + 0.75f * frac)
    val ink = if (bg.luminance() > 0.3f) Color(0xFF1C1917) else Color.White
    Box(Modifier.fillMaxWidth().aspectRatio(0.62f).clip(shape).background(bg).then(sel).clickable(onClick = onClick), contentAlignment = Alignment.Center) {
        Column(horizontalAlignment = Alignment.CenterHorizontally) {
            Text(num(p.kwh, 2), style = MaterialTheme.typography.labelLarge, color = ink, fontWeight = FontWeight.SemiBold)
            Text("kWh", style = MaterialTheme.typography.labelSmall, color = ink.copy(alpha = 0.8f))
        }
    }
}

/** One line on how the panels are compared, when the roof has more than one face. */
fun groupsText(g: PanelGroups): String =
    "Your panels face different ways, so each is compared with its own group: " +
        g.names.indices.joinToString(", ") { "${g.name(it)} (${g.count(it)})" } + "."
