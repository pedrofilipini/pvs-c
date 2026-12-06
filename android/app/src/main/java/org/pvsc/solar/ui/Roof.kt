package org.pvsc.solar.ui

import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.lerp
import androidx.compose.ui.graphics.luminance
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp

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
fun RoofMap(rows: List<List<RoofSpot?>>, selected: String?, onTap: (String) -> Unit) {
    val maxKwh = rows.flatten().maxOfOrNull { it?.panel?.kwh ?: 0.0 }?.coerceAtLeast(0.001) ?: 0.001
    val cols = rows.maxOfOrNull { it.size } ?: 0
    rows.forEach { row ->
        Row(Modifier.fillMaxWidth().padding(vertical = 3.dp), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
            for (c in 0 until cols) {
                val spot = row.getOrNull(c)
                Box(Modifier.weight(1f).aspectRatio(0.62f)) {
                    if (spot != null) PanelTile(spot.panel, maxKwh, spot.panel != null && spot.panel.serial == selected) { spot.panel?.let { onTap(it.serial) } }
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
