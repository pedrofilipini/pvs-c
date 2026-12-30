package org.pvsc.solar.widget

import android.content.Context
import android.content.res.Configuration
import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.DashPathEffect
import android.graphics.Paint
import android.graphics.Path
import androidx.compose.runtime.Composable
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.toArgb
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.DpSize
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.datastore.preferences.core.Preferences
import androidx.datastore.preferences.core.longPreferencesKey
import androidx.glance.ColorFilter
import androidx.glance.GlanceId
import androidx.glance.GlanceModifier
import androidx.glance.Image
import androidx.glance.ImageProvider
import androidx.glance.LocalContext
import androidx.glance.LocalSize
import androidx.glance.action.actionStartActivity
import androidx.glance.action.clickable
import androidx.glance.appwidget.GlanceAppWidget
import androidx.glance.appwidget.GlanceAppWidgetReceiver
import androidx.glance.appwidget.SizeMode
import androidx.glance.appwidget.action.actionRunCallback
import androidx.glance.appwidget.provideContent
import androidx.glance.background
import androidx.glance.currentState
import androidx.glance.layout.Alignment
import androidx.glance.layout.Column
import androidx.glance.layout.Row
import androidx.glance.layout.RowScope
import androidx.glance.layout.Spacer
import androidx.glance.layout.fillMaxSize
import androidx.glance.layout.fillMaxWidth
import androidx.glance.layout.height
import androidx.glance.layout.padding
import androidx.glance.layout.size
import androidx.glance.layout.width
import androidx.glance.state.GlanceStateDefinition
import androidx.glance.state.PreferencesGlanceStateDefinition
import androidx.glance.text.FontWeight
import androidx.glance.text.Text
import androidx.glance.text.TextStyle
import androidx.glance.unit.ColorProvider
import org.pvsc.solar.MainActivity
import org.pvsc.solar.R
import org.pvsc.solar.data.CurvePoint
import org.pvsc.solar.data.Summary
import org.pvsc.solar.data.loadForWidget
import org.pvsc.solar.data.parseSummary
import org.pvsc.solar.data.pvsOnly
import org.pvsc.solar.ui.Pal
import org.pvsc.solar.ui.ThemeMode
import org.pvsc.solar.ui.homeMeasured
import org.pvsc.solar.ui.kw
import org.pvsc.solar.ui.kwh
import org.pvsc.solar.ui.kwhParts
import org.pvsc.solar.ui.num
import kotlin.math.abs
import androidx.glance.color.ColorProvider as DayNight

/**
 * Changed by [Widgets.redrawAll] for every redraw. Reading it in the content makes Glance
 * recompose, and the content then reads the saved data again: a widget that is already showing
 * would otherwise keep the data it had when it was first drawn.
 */
internal val REDRAW = longPreferencesKey("redraw")

/** "Updating…" is shown at most this long, even if an update never reports back. */
private const val UPDATING_MAX_MS = 60_000L

/** What a widget shows, read from what the app and [RefreshWorker] saved on the phone. */
internal class WidgetData(
    val connected: Boolean,
    val summary: Summary?,
    /** Phone time (ms) the summary was received. */
    val at: Long,
    val error: String?,
    val refreshing: Boolean,
    val theme: ThemeMode,
    /** the place reads its PVS without pvsapp */
    val pvsOnly: Boolean = false,
) {
    companion object {
        fun load(ctx: Context): WidgetData {
            val p = ctx.getSharedPreferences(Widgets.PREFS, Context.MODE_PRIVATE)
            val since = p.getLong("widget_refreshing_at", 0L)
            val direct = pvsOnly(p) != null          // the PVS without pvsapp: solar and home use, no more
            val pvs = if (direct) loadForWidget(p) else null
            return WidgetData(
                connected = direct || p.getString("address", null) != null,
                pvsOnly = direct,
                summary = if (direct) pvs?.first else p.getString("summary_json", null)?.let { runCatching { parseSummary(it) }.getOrNull() },
                at = if (direct) pvs?.second ?: 0L else p.getLong("summary_at", 0L),
                error = p.getString("widget_error", null),
                refreshing = p.getBoolean("widget_refreshing", false) && System.currentTimeMillis() - since < UPDATING_MAX_MS,
                theme = runCatching { ThemeMode.valueOf(p.getString("theme", "System")!!) }.getOrDefault(ThemeMode.System),
            )
        }
    }
}

/** The app's colours: day/night following the phone, or fixed when Settings says Day or Night. */
private class Colors(private val mode: ThemeMode) {
    private fun c(day: Long, night: Long): ColorProvider = when (mode) {
        ThemeMode.System -> DayNight(Color(day), Color(night))
        ThemeMode.Light -> ColorProvider(Color(day))
        ThemeMode.Dark -> ColorProvider(Color(night))
    }
    /** Rounded background (an image, so the corners are round on Android 11 and older too). */
    val bg: ImageProvider = ImageProvider(
        when (mode) {
            ThemeMode.System -> R.drawable.widget_bg
            ThemeMode.Light -> R.drawable.widget_bg_day
            ThemeMode.Dark -> R.drawable.widget_bg_night
        }
    )
    val text = c(0xFF2B211A, 0xFFF1ECE6)
    val muted = c(0xFF6E6359, 0xFFA8A29B)
    val solar = c(0xFFB45309, 0xFFFBBF24)
    val home = c(0xFF2563EB, 0xFF7FB0F8)
    val moon = c(0xFF8A94A6, 0xFFF3E3A6)
    val warning = ColorProvider(Pal.warning)
    val critical = ColorProvider(Pal.critical)
}

/** "10:42" in the phone's 12/24-hour format. */
private fun clock(ctx: Context, ms: Long): String = android.text.format.DateFormat.getTimeFormat(ctx).format(java.util.Date(ms))

/** When the data is from (shown next to ⟳), or what is going on. */
private fun statusText(ctx: Context, d: WidgetData): String = when {
    d.refreshing -> "Updating…"
    d.summary == null -> d.error ?: "No data yet"
    d.error != null -> "${clock(ctx, d.at)} · ${d.error}"
    else -> clock(ctx, d.at)
}

private fun statusColor(d: WidgetData, col: Colors) = if (d.error != null && !d.refreshing) col.warning else col.muted

/** Red or orange when something needs attention (the app's alerts), else null. */
private fun attention(s: Summary?, col: Colors): ColorProvider? = when {
    s == null -> null
    s.state == "offline" || s.alerts.any { it.level == "critical" } -> col.critical
    s.alerts.any { it.level == "warning" } -> col.warning
    else -> null
}

private val openApp get() = actionStartActivity<MainActivity>()

/** ⟳: an 18 dp icon in a [touch] dp touch area. */
@Composable
private fun RefreshButton(col: Colors, touch: Int = 32) {
    Image(
        provider = ImageProvider(R.drawable.ic_widget_refresh),
        contentDescription = "Refresh",
        colorFilter = ColorFilter.tint(col.muted),
        modifier = GlanceModifier.size(touch.dp).padding(((touch - 18) / 2).dp).clickable(actionRunCallback<RefreshAction>()),
    )
}

@Composable
private fun Dot(color: ColorProvider) {
    Spacer(GlanceModifier.width(6.dp))
    Image(ImageProvider(R.drawable.widget_dot), contentDescription = "Needs attention", colorFilter = ColorFilter.tint(color), modifier = GlanceModifier.size(8.dp))
}

/** Power now: big number, small unit, and the attention dot. */
@Composable
private fun PowerNow(s: Summary?, col: Colors, big: Int, unit: Int) {
    Row(verticalAlignment = Alignment.CenterVertically) {
        Text(kw(s?.live?.solarKw), style = TextStyle(color = col.solar, fontSize = big.sp, fontWeight = FontWeight.Bold), maxLines = 1)
        Text(" kW", style = TextStyle(color = col.solar, fontSize = unit.sp, fontWeight = FontWeight.Medium), maxLines = 1)
        attention(s, col)?.let { Dot(it) }
    }
}

@Composable
private fun NotConnected(col: Colors) {
    Column(
        GlanceModifier.fillMaxSize().background(col.bg).padding(horizontal = 14.dp).clickable(openApp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Text("Solar", style = TextStyle(color = col.solar, fontSize = 15.sp, fontWeight = FontWeight.Bold))
        Text("Tap to connect to your collector", style = TextStyle(color = col.muted, fontSize = 12.sp), maxLines = 2)
    }
}

/** Both widgets keep a [REDRAW] stamp in Glance's state (see [Widgets.redrawAll]). */
abstract class SolarWidget : GlanceAppWidget() {
    override val stateDefinition: GlanceStateDefinition<*> = PreferencesGlanceStateDefinition
}

private val SMALL_SHORT = DpSize(110.dp, 40.dp)
private val SMALL_TALL = DpSize(110.dp, 72.dp)

/** "Solar now", 2x1: power now, energy today, when it was updated, ⟳. */
class SmallWidget : SolarWidget() {
    override val sizeMode = SizeMode.Responsive(setOf(SMALL_SHORT, SMALL_TALL))

    override suspend fun provideGlance(context: Context, id: GlanceId) {
        provideContent {
            currentState<Preferences>()[REDRAW]   // recompose, and so reload, on every redraw
            SmallContent(WidgetData.load(context))
        }
    }
}

@Composable
internal fun SmallContent(d: WidgetData) {
    val ctx = LocalContext.current
    val col = Colors(d.theme)
    if (!d.connected) return NotConnected(col)
    val s = d.summary
    val tall = LocalSize.current.height >= SMALL_TALL.height
    if (d.pvsOnly) return PvsSmall(d, col, tall)
    if (isNight(s)) return SmallNight(d, col, tall)
    val today = s?.today?.solarKwh?.let { "${kwh(it)} today" } ?: ""
    Column(
        GlanceModifier.fillMaxSize().background(col.bg).padding(start = 14.dp, end = 4.dp, top = 6.dp, bottom = 2.dp).clickable(openApp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        PowerNow(s, col, big = 24, unit = 13)
        if (tall) Text(today, style = TextStyle(color = col.text, fontSize = 13.sp, fontWeight = FontWeight.Medium), maxLines = 1)
        // time and ⟳ together at the bottom, as on the larger widget
        Row(GlanceModifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
            Text(
                if (tall) statusText(ctx, d)
                else listOf(today, statusText(ctx, d)).filter { it.isNotEmpty() }.joinToString(" · "),
                style = TextStyle(color = statusColor(d, col), fontSize = 11.sp), maxLines = 1,
                modifier = GlanceModifier.defaultWeight(),
            )
            RefreshButton(col, touch = 26)
        }
    }
}

/** The small widget without pvsapp: solar and home use right now. */
@Composable
private fun PvsSmall(d: WidgetData, col: Colors, tall: Boolean) {
    val ctx = LocalContext.current
    val home = d.summary?.takeIf { it.sources.showHome }?.let { "Home ${kw(it.live?.homeKw)} kW" } ?: ""
    Column(
        GlanceModifier.fillMaxSize().background(col.bg).padding(start = 14.dp, end = 4.dp, top = 6.dp, bottom = 2.dp).clickable(openApp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        PowerNow(d.summary, col, big = 24, unit = 13)
        if (tall) Text(home, style = TextStyle(color = col.home, fontSize = 13.sp, fontWeight = FontWeight.Medium), maxLines = 1)
        Row(GlanceModifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
            Text(
                if (tall) statusText(ctx, d) else listOf(home, statusText(ctx, d)).filter { it.isNotEmpty() }.joinToString(" · "),
                style = TextStyle(color = statusColor(d, col), fontSize = 11.sp), maxLines = 1, modifier = GlanceModifier.defaultWeight(),
            )
            RefreshButton(col, touch = 26)
        }
    }
}

/** The larger widget without pvsapp: the same two numbers; the PVS knows no curve and no "today". */
@Composable
private fun PvsLarge(d: WidgetData, col: Colors) {
    val ctx = LocalContext.current
    Column(GlanceModifier.fillMaxSize().background(col.bg).padding(start = 14.dp, top = 10.dp, bottom = 2.dp).clickable(openApp)) {
        Column(GlanceModifier.fillMaxWidth().defaultWeight(), verticalAlignment = Alignment.CenterVertically) {
            PowerNow(d.summary, col, big = 32, unit = 15)
            Text("Solar now", style = TextStyle(color = col.muted, fontSize = 11.sp), maxLines = 1)
            if (d.summary?.sources?.showHome == true) {
                Spacer(GlanceModifier.height(6.dp))
                HomeNow(d.summary, col, big = 32, unit = " kW", unitSize = 15, dot = false)
                Text("Home is using", style = TextStyle(color = col.muted, fontSize = 11.sp), maxLines = 1)
            }
        }
        Row(GlanceModifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
            Text(statusText(ctx, d), style = TextStyle(color = statusColor(d, col), fontSize = 11.sp), maxLines = 1, modifier = GlanceModifier.defaultWeight())
            RefreshButton(col)
        }
    }
}

/** "Solar today", 3x2: power now and energy today, today's curve, home and grid, time and ⟳. */
class CurveWidget : SolarWidget() {
    override val sizeMode = SizeMode.Exact

    override suspend fun provideGlance(context: Context, id: GlanceId) {
        provideContent {
            currentState<Preferences>()[REDRAW]   // recompose, and so reload, on every redraw
            CurveContent(WidgetData.load(context))
        }
    }
}

@Composable
internal fun CurveContent(d: WidgetData) {
    val ctx = LocalContext.current
    val size = LocalSize.current
    val col = Colors(d.theme)
    if (!d.connected) return NotConnected(col)
    if (d.pvsOnly) return PvsLarge(d, col)
    val s = d.summary
    val l = s?.live
    if (isNight(s)) return CurveNight(d, col)
    Column(GlanceModifier.fillMaxSize().background(col.bg).padding(start = 14.dp, top = 10.dp, bottom = 2.dp).clickable(openApp)) {
        // top: power now (left), energy today (right)
        Row(GlanceModifier.fillMaxWidth().padding(end = 14.dp), verticalAlignment = Alignment.Bottom) {
            Column(GlanceModifier.defaultWeight()) {
                PowerNow(s, col, big = 28, unit = 14)
                Text("Solar now", style = TextStyle(color = col.muted, fontSize = 11.sp), maxLines = 1)
            }
            // the unit goes in the label, so the number stays short and clear of the dot (13.8, not 13.8 kWh)
            Column(GlanceModifier.padding(start = 8.dp), horizontalAlignment = Alignment.End) {
                val (n, u) = kwhParts(s?.today?.solarKwh)
                Text(n, style = TextStyle(color = col.text, fontSize = 18.sp, fontWeight = FontWeight.Bold), maxLines = 1)
                Text("$u today", style = TextStyle(color = col.muted, fontSize = 11.sp), maxLines = 1)
            }
        }
        // middle: the curve fills what is left
        val chartW = (size.width - 28.dp).coerceAtLeast(40.dp)
        val chartH = (size.height - 98.dp).coerceAtLeast(24.dp)
        Spacer(GlanceModifier.height(6.dp))
        if (s != null) {
            Image(
                provider = ImageProvider(curveBitmap(ctx, s, chartW, chartH, d.theme)),
                contentDescription = "Today's solar production and home use",
                modifier = GlanceModifier.width(chartW).height(chartH),
            )
        } else Spacer(GlanceModifier.height(chartH))
        // bottom: home use in the blue of its line, so it also explains the chart; time and ⟳
        Row(GlanceModifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
            Text(
                when {
                    homeMeasured(l) && s?.sources?.showHome != false -> "Home ${kw(l?.homeKw)} kW"
                    s?.sources?.solarFromPanels == true -> "All panels added up"
                    else -> ""
                },
                style = TextStyle(color = if (homeMeasured(l) && s?.sources?.showHome != false) col.home else col.muted, fontSize = 11.sp, fontWeight = FontWeight.Medium),
                maxLines = 1,
                modifier = GlanceModifier.defaultWeight(),
            )
            Text(statusText(ctx, d), style = TextStyle(color = statusColor(d, col), fontSize = 11.sp), maxLines = 1)
            RefreshButton(col)
        }
    }
}

/**
 * Today's 10-minute curve as an image: solar as a filled area, home use as a line, yesterday's
 * solar dashed for comparison, and a dot at the latest reading. The time axis covers the
 * daylight hours (from yesterday's and today's production, 6:00 to 20:00 when there is none),
 * so it doesn't jump during the day.
 */
private fun curveBitmap(ctx: Context, s: Summary, w: Dp, h: Dp, mode: ThemeMode): Bitmap {
    val dens = ctx.resources.displayMetrics.density
    val wp = (w.value * dens).toInt().coerceIn(40, 1600)
    val hp = (h.value * dens).toInt().coerceIn(20, 900)
    val bmp = Bitmap.createBitmap(wp, hp, Bitmap.Config.ARGB_8888)
    val cv = Canvas(bmp)
    val nightUi = when (mode) {
        ThemeMode.Dark -> true
        ThemeMode.Light -> false
        ThemeMode.System -> (ctx.resources.configuration.uiMode and Configuration.UI_MODE_NIGHT_MASK) == Configuration.UI_MODE_NIGHT_YES
    }
    val solarCol = if (nightUi) 0xFFFBBF24.toInt() else Pal.solar.toArgb()
    val axisCol = if (nightUi) 0x33FFFFFF else 0x22000000

    fun secs(points: List<CurvePoint>, start: Long) = points.filter { (it.solarKw ?: 0.0) > 0.02 }.map { it.t - start }
    val lit = secs(s.curveToday, s.todayStart) + secs(s.curveYesterday, s.yesterdayStart)
    val from = ((lit.minOrNull() ?: 6 * 3600L) - 1800).coerceAtLeast(0)
    val to = ((lit.maxOrNull() ?: 20 * 3600L) + 2400).coerceAtMost(24 * 3600L).coerceAtLeast(from + 3600)
    val maxKw = (s.curveToday.flatMap { listOfNotNull(it.solarKw, it.homeKw) } +
        s.curveYesterday.mapNotNull { it.solarKw } + listOfNotNull(0.5)).max() * 1.08

    val stroke = 1.8f * dens
    val pad = 4 * dens                       // room for the end dot
    fun x(t: Long, start: Long) = pad + ((t - start + 300 - from).toFloat() / (to - from)) * (wp - 2 * pad)
    fun y(kw: Double) = hp - 1 - (kw / maxKw).toFloat() * (hp - pad * 2)

    cv.drawLine(0f, hp - 1f, wp.toFloat(), hp - 1f, Paint().apply { color = axisCol; strokeWidth = dens })

    fun path(points: List<CurvePoint>, start: Long, v: (CurvePoint) -> Double?): Path? {
        val pts = points.filter { v(it) != null }
        if (pts.size < 2) return null
        return Path().apply { pts.forEachIndexed { i, pt -> val px = x(pt.t, start); val py = y(v(pt)!!); if (i == 0) moveTo(px, py) else lineTo(px, py) } }
    }

    // yesterday, dashed
    path(s.curveYesterday.filter { it.t - s.yesterdayStart in from..to }, s.yesterdayStart) { it.solarKw }?.let {
        cv.drawPath(it, Paint(Paint.ANTI_ALIAS_FLAG).apply {
            style = Paint.Style.STROKE; strokeWidth = dens * 1.2f; color = solarCol; alpha = 120
            pathEffect = DashPathEffect(floatArrayOf(4 * dens, 3 * dens), 0f)
        })
    }
    val today = s.curveToday.filter { it.t - s.todayStart in from..to }
    // home use
    path(today, s.todayStart) { it.homeKw }?.let {
        cv.drawPath(it, Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.STROKE; strokeWidth = stroke * 0.75f; color = Pal.home.toArgb(); alpha = 200; strokeJoin = Paint.Join.ROUND })
    }
    // today's solar: area, line, and a dot at the latest reading
    val sPts = today.filter { it.solarKw != null }
    path(today, s.todayStart) { it.solarKw }?.let { line ->
        val area = Path(line).apply { lineTo(x(sPts.last().t, s.todayStart), hp.toFloat()); lineTo(x(sPts.first().t, s.todayStart), hp.toFloat()); close() }
        cv.drawPath(area, Paint(Paint.ANTI_ALIAS_FLAG).apply { color = solarCol; alpha = 70 })
        cv.drawPath(line, Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.STROKE; strokeWidth = stroke; color = solarCol; strokeJoin = Paint.Join.ROUND })
    }
    sPts.lastOrNull()?.let { cv.drawCircle(x(it.t, s.todayStart), y(it.solarKw!!), 3 * dens, Paint(Paint.ANTI_ALIAS_FLAG).apply { color = solarCol }) }
    return bmp
}


/* ---------------- night: the panels have stopped, so show the home and the last 24 hours ----------------
 * Night is the summary's "daylight": false, the same rule pvsapp uses for silent panels: the sun
 * is down when no panel has reported for an hour (and solar isn't producing). An older pvsapp
 * doesn't send it, and then the widgets stay as in the day. */

internal fun isNight(s: Summary?): Boolean = s?.daylight == false && s.sources.showHome
/* (a PVS that doesn't measure home use has nothing to show at night but solar: it keeps the day layout) */

/** Home power now: big number in the home's blue, small unit, and the attention dot. */
@Composable
private fun HomeNow(s: Summary?, col: Colors, big: Int, unit: String, unitSize: Int, dot: Boolean = true) {
    val l = s?.live
    Row(verticalAlignment = Alignment.CenterVertically) {
        Text(if (homeMeasured(l)) kw(l?.homeKw) else "–", style = TextStyle(color = col.home, fontSize = big.sp, fontWeight = FontWeight.Bold), maxLines = 1)
        Text(unit, style = TextStyle(color = col.home, fontSize = unitSize.sp, fontWeight = FontWeight.Medium), maxLines = 1)
        if (dot) attention(s, col)?.let { Dot(it) }
    }
}

/**
 * Net to grid over the last 24 hours, signed like the dashboard's "Net to grid" tiles:
 * + = more made than used (sent out), − = more used than made (bought), no sign near 0.
 */
private fun signOf(net: Double): String = if (abs(net) < 0.05) "" else if (net > 0) "+" else "−"

/** Like the dashboard: solar's colour when +, the home's when −. */
private fun netColor(net: Double?, col: Colors): ColorProvider =
    if (net == null || abs(net) < 0.05) col.text else if (net > 0) col.solar else col.home


@Composable
private fun SmallNight(d: WidgetData, col: Colors, tall: Boolean) {
    val ctx = LocalContext.current
    val s = d.summary
    val net = s?.last24h?.gridKwh?.let { -it }   // grid_kwh is + when bought
    Column(
        GlanceModifier.fillMaxSize().background(col.bg).padding(start = 14.dp, end = 4.dp, top = 6.dp, bottom = 2.dp).clickable(openApp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        // home use now, and the moon in the corner
        Row(GlanceModifier.fillMaxWidth().padding(end = 8.dp), verticalAlignment = Alignment.CenterVertically) {
            Column(GlanceModifier.defaultWeight()) { HomeNow(s, col, big = 24, unit = " kW home", unitSize = 13) }
            Image(ImageProvider(R.drawable.ic_widget_moon), contentDescription = "Night", colorFilter = ColorFilter.tint(col.moon), modifier = GlanceModifier.size(20.dp))
        }
        // net to grid over the last 24 hours, signed and coloured like the dashboard
        if (tall && net != null) Row(verticalAlignment = Alignment.Bottom) {
            Text("${signOf(net)}${kwh(abs(net))}", style = TextStyle(color = netColor(net, col), fontSize = 13.sp, fontWeight = FontWeight.Bold), maxLines = 1)
            Text(" net to grid, 24 h", style = TextStyle(color = col.muted, fontSize = 11.sp), maxLines = 1)
        }
        Row(GlanceModifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
            if (!tall && net != null) {
                Text("${signOf(net)}${kwh(abs(net))}", style = TextStyle(color = netColor(net, col), fontSize = 11.sp, fontWeight = FontWeight.Bold), maxLines = 1)
                Text(" net · ", style = TextStyle(color = col.muted, fontSize = 11.sp), maxLines = 1)
            }
            Text(statusText(ctx, d), style = TextStyle(color = statusColor(d, col), fontSize = 11.sp), maxLines = 1, modifier = GlanceModifier.defaultWeight())
            RefreshButton(col, touch = 26)
        }
    }
}

@Composable
private fun CurveNight(d: WidgetData, col: Colors) {
    val ctx = LocalContext.current
    val s = d.summary
    val e = s?.last24h
    Column(GlanceModifier.fillMaxSize().background(col.bg).padding(start = 14.dp, top = 10.dp, bottom = 2.dp).clickable(openApp)) {
        // top: home use now (at night the grid power is the same, so it isn't repeated), and a moon
        Row(GlanceModifier.fillMaxWidth().padding(end = 12.dp)) {
            Column(GlanceModifier.defaultWeight()) {
                HomeNow(s, col, big = 28, unit = " kW", unitSize = 14)
                Text("Home now", style = TextStyle(color = col.muted, fontSize = 11.sp), maxLines = 1)
            }
            Image(
                ImageProvider(R.drawable.ic_widget_moon), contentDescription = "Night",
                colorFilter = ColorFilter.tint(col.moon), modifier = GlanceModifier.size(26.dp),
            )
        }
        // middle: the last 24 hours in three even columns, so nothing drops to zero at midnight.
        // Net to grid, signed like the dashboard: + = more made than used (sent out), − = more
        // used than made (bought); in solar's colour when +, the home's when −.
        Column(GlanceModifier.defaultWeight().fillMaxWidth().padding(end = 14.dp), verticalAlignment = Alignment.CenterVertically) {
            Text("Last 24 hours, kWh", style = TextStyle(color = col.muted, fontSize = 11.sp), maxLines = 1)
            Spacer(GlanceModifier.height(3.dp))
            if (e != null) Row(GlanceModifier.fillMaxWidth()) {
                Stat(e.solarKwh, "Solar", col.solar, col, Alignment.Start)
                Stat(e.homeKwh, "Home", col.home, col, Alignment.CenterHorizontally)
                val net = e.gridKwh?.let { -it }   // grid_kwh is + when bought
                Stat(net, "Net", netColor(net, col), col, Alignment.End, sign = true)
            } else Text("No data yet", style = TextStyle(color = col.muted, fontSize = 12.sp), maxLines = 1)
        }
        // bottom: time and ⟳
        Row(GlanceModifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
            Spacer(GlanceModifier.defaultWeight())
            Text(statusText(ctx, d), style = TextStyle(color = statusColor(d, col), fontSize = 11.sp), maxLines = 1)
            RefreshButton(col)
        }
    }
}

/** One of the night widget's three columns (left, centred, right: lined up with the widget's edges): the kWh (unit in the heading) in its colour, a small label under it. */
@Composable
private fun RowScope.Stat(v: Double?, label: String, color: ColorProvider, col: Colors, align: Alignment.Horizontal, sign: Boolean = false) {
    Column(GlanceModifier.defaultWeight(), horizontalAlignment = align) {
        Text(if (v == null) "–" else (if (sign) signOf(v) else "") + num(abs(v), if (abs(v) >= 100) 0 else 1), style = TextStyle(color = color, fontSize = 20.sp, fontWeight = FontWeight.Bold), maxLines = 1)
        Text(label, style = TextStyle(color = col.muted, fontSize = 11.sp), maxLines = 1)
    }
}

/** Starts the 15-minute updates when the first widget is placed, and fills it right away. */
abstract class SolarWidgetReceiver : GlanceAppWidgetReceiver() {
    override fun onEnabled(context: Context) {
        super.onEnabled(context)
        Widgets.schedule(context)
        Widgets.enqueueNow(context)
    }
}

class SmallWidgetReceiver : SolarWidgetReceiver() {
    override val glanceAppWidget: GlanceAppWidget = SmallWidget()
}

class CurveWidgetReceiver : SolarWidgetReceiver() {
    override val glanceAppWidget: GlanceAppWidget = CurveWidget()
}
