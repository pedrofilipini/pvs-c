package org.pvsc.solar.ui

import org.pvsc.solar.data.CurvePoint
import org.pvsc.solar.data.Live
import org.pvsc.solar.data.Sources
import org.pvsc.solar.data.Summary
import java.time.LocalDate
import java.time.YearMonth
import java.time.format.DateTimeFormatter
import java.time.format.FormatStyle
import java.util.Locale
import kotlin.math.abs
import kotlin.math.roundToInt

fun num(v: Double, decimals: Int): String = String.format(Locale.getDefault(), "%,.${decimals}f", v)

/** Power: "2.81" below 10 kW, "12.3" above. */
fun kw(v: Double?): String = when {
    v == null -> "–"
    abs(v) < 10 -> num(v, 2)
    else -> num(v, 1)
}

/** Energy split into number and unit: ("7.6", "kWh"), ("532", "kWh"), ("23.0", "MWh"). */
fun kwhParts(v: Double?): Pair<String, String> = when {
    v == null -> "–" to "kWh"
    abs(v) >= 10_000 -> num(v / 1000, 1) to "MWh"
    abs(v) >= 100 -> num(v, 0) to "kWh"
    else -> num(v, 1) to "kWh"
}

/** Energy with its unit: "7.6 kWh", "532 kWh", "23.0 MWh". */
fun kwh(v: Double?): String = if (v == null) "–" else kwhParts(v).let { (n, u) -> "$n $u" }

/** Money: "$14.10", "$1,952" from $1,000 up. */
fun usd(v: Double?): String = when {
    v == null -> "–"
    abs(v) >= 1000 -> (if (v < 0) "−$" else "$") + num(abs(v), 0)
    else -> (if (v <= -0.005) "−$" else "$") + num(abs(v), 2)
}

fun pct(frac: Double): String = "${(frac * 100).roundToInt()}%"

/** "just now", "5 min ago", "3 h ago", "2 days ago". */
fun ago(seconds: Long): String = when {
    seconds < 45 -> "just now"
    seconds < 3600 -> "${(seconds + 30) / 60} min ago"
    seconds < 48 * 3600 -> "${(seconds + 1800) / 3600} h ago"
    else -> "${seconds / 86400} days ago"
}

/**
 * False when this system has no consumption meter: home use is then missing, or reads 0 W
 * with the grid also at 0 W while solar produces, which can't happen (the power has to go
 * somewhere). Home and grid figures are meaningless then, so the app shows "–" for both.
 */
fun homeMeasured(l: Live?): Boolean {
    val h = l?.homeKw ?: return false
    return !((l.solarKw ?: 0.0) > 0.05 && abs(h) < 0.01 && abs(l.gridKw ?: 0.0) < 0.01)
}

/** Today's home use, or null when it wasn't measured (missing, or 0 while solar produced). */
fun homeKwhMeasured(solarKwh: Double?, homeKwh: Double?): Double? =
    if (homeKwh == null || (homeKwh < 0.01 && (solarKwh ?: 0.0) > 0.1)) null else homeKwh

/** One plain sentence about what is happening right now. */
fun headline(l: Live?, src: Sources = Sources()): String {
    if (l == null) return "Waiting for live data from your solar system…"
    val s = l.solarKw ?: 0.0
    if (!homeMeasured(l)) return when {
        s < 0.01 -> "Not producing right now."
        src.solarFromPanels -> "Producing ${kw(s)} kW, all panels added up."
        src.showHome -> "Producing ${kw(s)} kW. This system doesn't measure home use."
        else -> "Producing ${kw(s)} kW."
    }
    val h = l.homeKw ?: 0.0
    val g = l.gridKw ?: 0.0
    return when {
        s < 0.01 -> "Not producing right now. Your home is using ${kw(h)} kW from the grid."
        g < -0.005 -> "Solar covers everything your home uses and sends ${kw(-g)} kW to the grid."
        g > 0.005 && h > 0 -> "Solar covers ${pct((s / h).coerceAtMost(1.0))} of what your home uses; ${kw(g)} kW comes from the grid."
        else -> "Solar covers exactly what your home uses."
    }
}

/** kWh under a 10-minute curve, counting only buckets that started before [untilS] seconds into the day. */
private fun energyOf(points: List<CurvePoint>, dayStart: Long, untilS: Long): Double =
    points.filter { it.t - dayStart < untilS }.sumOf { (it.solarKw ?: 0.0) / 6.0 }

/** Today's production compared with yesterday's up to the same time of day (1.17 = 17% more); null if unknown. */
fun vsYesterday(s: Summary): Double? {
    val elapsed = s.now - s.todayStart
    val y = energyOf(s.curveYesterday, s.yesterdayStart, elapsed)
    if (y < 0.2) return null
    return energyOf(s.curveToday, s.todayStart, elapsed) / y
}

private val dayFmt = DateTimeFormatter.ofPattern("EEE d MMM", Locale.getDefault())
private val dayShort = DateTimeFormatter.ofPattern("d", Locale.getDefault())
private val monthFmt = DateTimeFormatter.ofPattern("MMMM yyyy", Locale.getDefault())
private val monthShort = DateTimeFormatter.ofPattern("MMM", Locale.getDefault())
private val dayLong = DateTimeFormatter.ofPattern("d MMM", Locale.getDefault())
private val monthLong = DateTimeFormatter.ofPattern("MMM yy", Locale.getDefault())
private val dateFmt = DateTimeFormatter.ofLocalizedDate(FormatStyle.MEDIUM)

/** Long label for a history key: "Fri 5 Dec", "December 2026", "2026". */
fun periodLabel(key: String): String = runCatching {
    when (key.length) {
        10 -> LocalDate.parse(key).format(dayFmt)
        7 -> YearMonth.parse(key).format(monthFmt)
        else -> key
    }
}.getOrDefault(key)

/** Short axis label: day of month, month name, or year; with the month or the year too when [long]. */
fun periodShort(key: String, long: Boolean = false): String = runCatching {
    when (key.length) {
        10 -> LocalDate.parse(key).format(if (long) dayLong else dayShort)
        7 -> YearMonth.parse(key).format(if (long) monthLong else monthShort)
        else -> key
    }
}.getOrDefault(key)

fun dateLabel(key: String): String = runCatching { LocalDate.parse(key).format(dateFmt) }.getOrDefault(key)

/** Last 6 digits of a serial number, the way the roof map and the dashboard show it. */
fun shortSerial(sn: String): String = if (sn.length > 6) sn.takeLast(6) else sn
