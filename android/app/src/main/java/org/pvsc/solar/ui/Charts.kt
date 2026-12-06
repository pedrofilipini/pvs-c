package org.pvsc.solar.ui

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.material3.MaterialTheme
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.PathEffect
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.StrokeJoin
import androidx.compose.ui.graphics.drawscope.DrawScope
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.text.TextMeasurer
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.drawText
import androidx.compose.ui.text.rememberTextMeasurer
import androidx.compose.ui.unit.dp
import org.pvsc.solar.data.CurvePoint
import org.pvsc.solar.data.PanelDay
import org.pvsc.solar.data.Period
import kotlin.math.ceil
import kotlin.math.max

/** A rounded-up axis maximum: 0.5, 1, 2, 3, 4, 5, 6, 8, 10, 15, 20, … */
private fun niceMax(v: Double): Double {
    val steps = doubleArrayOf(0.5, 1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 8.0, 10.0, 15.0, 20.0, 30.0, 40.0, 50.0, 60.0, 80.0, 100.0)
    var scale = 1.0
    var x = v
    while (x > 100) { x /= 10; scale *= 10 }
    return (steps.firstOrNull { it >= x } ?: 100.0) * scale
}

private fun DrawScope.label(tm: TextMeasurer, text: String, style: TextStyle, x: Float, y: Float, center: Boolean = false) {
    val r = tm.measure(text, style)
    drawText(r, topLeft = Offset(if (center) x - r.size.width / 2f else x, y))
}

/**
 * Today's solar production (filled, amber) and home use (blue line) from midnight to midnight,
 * with yesterday's production as a dashed line to compare against.
 */
@Composable
fun DayChart(
    today: List<CurvePoint>, todayStart: Long,
    yesterday: List<CurvePoint>, yesterdayStart: Long,
    nowS: Long,
    modifier: Modifier = Modifier,
    showNow: Boolean = true,
) {
    val tm = rememberTextMeasurer()
    val axis = MaterialTheme.colorScheme.outlineVariant
    val style = MaterialTheme.typography.labelSmall.copy(color = MaterialTheme.colorScheme.onSurfaceVariant)
    Canvas(modifier.fillMaxWidth().height(190.dp)) {
        val bottom = size.height - 18.dp.toPx()
        val top = 14.dp.toPx()
        val w = size.width
        val peak = (today.flatMap { listOf(it.solarKw ?: 0.0, it.homeKw ?: 0.0) } + yesterday.map { it.solarKw ?: 0.0 }).maxOrNull() ?: 0.0
        val yMax = niceMax(max(peak, 0.5))
        fun x(sec: Long) = (sec.toFloat() / 86400f).coerceIn(0f, 1f) * w
        fun y(kw: Double) = bottom - (kw / yMax).toFloat() * (bottom - top)

        // grid: midnight, 6, 12, 18, midnight; top line with the scale
        for (h in 0..4) {
            val xx = x(h * 6 * 3600L)
            drawLine(axis, Offset(xx, top), Offset(xx, bottom), strokeWidth = 1f)
            if (h in 1..3) label(tm, "${h * 6}:00", style, xx, bottom + 3.dp.toPx(), center = true)
        }
        drawLine(axis, Offset(0f, bottom), Offset(w, bottom), strokeWidth = 1.5f)
        drawLine(axis, Offset(0f, top), Offset(w, top), strokeWidth = 1f, pathEffect = PathEffect.dashPathEffect(floatArrayOf(6f, 6f)))
        label(tm, "${kw(yMax)} kW", style, 2.dp.toPx(), 0f)

        fun line(points: List<CurvePoint>, start: Long, v: (CurvePoint) -> Double?): Path {
            val p = Path()
            var first = true
            for (pt in points) {
                val value = v(pt) ?: continue
                val xx = x(pt.t - start + 300)
                if (first) p.moveTo(xx, y(value)) else p.lineTo(xx, y(value))
                first = false
            }
            return p
        }

        // yesterday's production, dashed
        drawPath(
            line(yesterday, yesterdayStart) { it.solarKw }, Pal.solar.copy(alpha = 0.55f),
            style = Stroke(1.5.dp.toPx(), pathEffect = PathEffect.dashPathEffect(floatArrayOf(10f, 8f)), join = StrokeJoin.Round),
        )
        // today's production, filled
        val solar = today.filter { it.solarKw != null }
        if (solar.isNotEmpty()) {
            val area = line(solar, todayStart) { it.solarKw }
            area.lineTo(x(solar.last().t - todayStart + 300), bottom)
            area.lineTo(x(solar.first().t - todayStart + 300), bottom)
            area.close()
            drawPath(area, Brush.verticalGradient(listOf(Pal.solar.copy(alpha = 0.45f), Pal.solar.copy(alpha = 0.08f)), startY = top, endY = bottom))
            drawPath(line(solar, todayStart) { it.solarKw }, Pal.solar, style = Stroke(2.dp.toPx(), join = StrokeJoin.Round))
        }
        // today's home use
        drawPath(line(today, todayStart) { it.homeKw }, Pal.home, style = Stroke(1.75.dp.toPx(), join = StrokeJoin.Round, cap = StrokeCap.Round))
        // now
        if (!showNow) return@Canvas
        val nx = x(nowS - todayStart)
        drawLine(Pal.solar.copy(alpha = 0.6f), Offset(nx, top), Offset(nx, bottom), strokeWidth = 1.dp.toPx())
    }
}

/**
 * Solar per period as bars, home use as a short blue mark on each bar. Tapping a bar selects it.
 */
@Composable
fun BarChart(
    periods: List<Period>,
    selected: Int?,
    onSelect: (Int) -> Unit,
    modifier: Modifier = Modifier,
) {
    val tm = rememberTextMeasurer()
    val axis = MaterialTheme.colorScheme.outlineVariant
    val style = MaterialTheme.typography.labelSmall.copy(color = MaterialTheme.colorScheme.onSurfaceVariant)
    val selColor = MaterialTheme.colorScheme.onSurface
    Canvas(
        modifier
            .fillMaxWidth()
            .height(210.dp)
            .pointerInput(periods) {
                detectTapGestures { o ->
                    if (periods.isNotEmpty()) onSelect((o.x / size.width * periods.size).toInt().coerceIn(0, periods.size - 1))
                }
            },
    ) {
        if (periods.isEmpty()) return@Canvas
        val bottom = size.height - 18.dp.toPx()
        val top = 14.dp.toPx()
        val peak = periods.maxOf { max(it.solarKwh ?: 0.0, it.homeKwh ?: 0.0) }
        val yMax = niceMax(max(peak, 1.0))
        fun y(v: Double) = bottom - (v / yMax).toFloat() * (bottom - top)
        val slot = size.width / periods.size
        val bw = (slot * 0.68f).coerceAtLeast(2f)

        drawLine(axis, Offset(0f, top), Offset(size.width, top), strokeWidth = 1f, pathEffect = PathEffect.dashPathEffect(floatArrayOf(6f, 6f)))
        drawLine(axis, Offset(0f, (top + bottom) / 2), Offset(size.width, (top + bottom) / 2), strokeWidth = 1f, pathEffect = PathEffect.dashPathEffect(floatArrayOf(6f, 6f)))
        label(tm, kwh(yMax), style, 2.dp.toPx(), 0f)

        val every = ceil(periods.size / 8.0).toInt().coerceAtLeast(1)
        periods.forEachIndexed { i, p ->
            val cx = slot * i + slot / 2
            val isSel = i == selected
            p.solarKwh?.let { v ->
                val yy = y(v)
                drawRoundRect(
                    if (selected == null || isSel) Pal.solar else Pal.solar.copy(alpha = 0.45f),
                    topLeft = Offset(cx - bw / 2, yy), size = Size(bw, bottom - yy), cornerRadius = CornerRadius(3.dp.toPx()),
                )
            }
            p.homeKwh?.let { v ->
                val yy = y(v)
                drawLine(Pal.home, Offset(cx - bw / 2 - 1.dp.toPx(), yy), Offset(cx + bw / 2 + 1.dp.toPx(), yy), strokeWidth = 2.5.dp.toPx(), cap = StrokeCap.Round)
            }
            if (isSel) drawRect(selColor, Offset(cx - bw / 2, bottom + 1.dp.toPx()), Size(bw, 2.dp.toPx()))
            if ((periods.size - 1 - i) % every == 0) label(tm, periodShort(p.key), style, cx, bottom + 4.dp.toPx(), center = true)
        }
        drawLine(axis, Offset(0f, bottom), Offset(size.width, bottom), strokeWidth = 1.5f)
    }
}

/**
 * Every panel's power through one day as thin lines, the selected one ([selected]) bold and in
 * colour. Tapping the chart selects the panel whose line is closest to the tap.
 */
@Composable
fun PanelCurves(
    panels: List<PanelDay>,
    dayStart: Long,
    selected: String?,
    onSelect: (String) -> Unit,
    modifier: Modifier = Modifier,
) {
    val tm = rememberTextMeasurer()
    val axis = MaterialTheme.colorScheme.outlineVariant
    val dim = MaterialTheme.colorScheme.onSurfaceVariant.copy(alpha = 0.28f)
    val style = MaterialTheme.typography.labelSmall.copy(color = MaterialTheme.colorScheme.onSurfaceVariant)
    val peakW = (panels.flatMap { p -> p.curve.map { it.kw * 1000 } }.maxOrNull() ?: 0.0)
    val yMax = niceMax(max(peakW, 50.0))
    Canvas(
        modifier
            .fillMaxWidth()
            .height(200.dp)
            .pointerInput(panels, dayStart) {
                detectTapGestures { o ->
                    val bottom = size.height - 18.dp.toPx()
                    val top = 14.dp.toPx()
                    val sec = (o.x / size.width * 86400).toLong()
                    // the panel whose value nearest this time of day is closest to the tap
                    panels.mapNotNull { p ->
                        val pt = p.curve.minByOrNull { kotlin.math.abs(it.t - dayStart + 300 - sec) } ?: return@mapNotNull null
                        if (kotlin.math.abs(pt.t - dayStart + 300 - sec) > 1800) return@mapNotNull null
                        val y = bottom - (pt.kw * 1000 / yMax).toFloat() * (bottom - top)
                        p.serial to kotlin.math.abs(y - o.y)
                    }.minByOrNull { it.second }?.let { onSelect(it.first) }
                }
            },
    ) {
        val bottom = size.height - 18.dp.toPx()
        val top = 14.dp.toPx()
        val w = size.width
        fun x(sec: Long) = (sec.toFloat() / 86400f).coerceIn(0f, 1f) * w
        fun y(watts: Double) = bottom - (watts / yMax).toFloat() * (bottom - top)

        for (h in 0..4) {
            val xx = x(h * 6 * 3600L)
            drawLine(axis, Offset(xx, top), Offset(xx, bottom), strokeWidth = 1f)
            if (h in 1..3) label(tm, "${h * 6}:00", style, xx, bottom + 3.dp.toPx(), center = true)
        }
        drawLine(axis, Offset(0f, bottom), Offset(w, bottom), strokeWidth = 1.5f)
        drawLine(axis, Offset(0f, top), Offset(w, top), strokeWidth = 1f, pathEffect = PathEffect.dashPathEffect(floatArrayOf(6f, 6f)))
        label(tm, "${num(yMax, 0)} W", style, 2.dp.toPx(), 0f)

        fun path(p: PanelDay): Path {
            val path = Path()
            var prev: Long? = null
            for (pt in p.curve) {
                val xx = x(pt.t - dayStart + 300)
                val yy = y(pt.kw * 1000)
                if (prev == null || pt.t - prev > 1200) path.moveTo(xx, yy) else path.lineTo(xx, yy)   // a gap: no data, no line
                prev = pt.t
            }
            return path
        }
        val sel = panels.firstOrNull { it.serial == selected }
        panels.filter { it !== sel }.forEach { p ->
            drawPath(path(p), if (sel == null) Pal.solar.copy(alpha = 0.55f) else dim, style = Stroke(1.dp.toPx(), join = StrokeJoin.Round))
        }
        sel?.let { drawPath(path(it), Pal.solar, style = Stroke(2.5.dp.toPx(), join = StrokeJoin.Round, cap = StrokeCap.Round)) }
    }
}
