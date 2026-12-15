package org.pvsc.solar.data

import org.json.JSONArray
import org.json.JSONObject

/** Highest /api/mobile/summary version this app understands (see docs/APP.md). */
const val SUPPORTED_API = 1

data class Energy(val key: String, val solarKwh: Double?, val homeKwh: Double?, val gridKwh: Double?)

/** Power right now. gridKw: positive = buying from the grid, negative = sending to it. */
data class Live(
    val solarKw: Double?, val homeKw: Double?, val gridKw: Double?,
    val batteryKw: Double?, val batterySoc: Double?,
)

/** 10-minute average; [t] is the start of the bucket (unix seconds). */
data class CurvePoint(val t: Long, val solarKw: Double?, val homeKw: Double?)

/** A panel's place on the roof drawing: its centre (x right, y down) and rotation in degrees. */
data class MapSpot(val serial: String, val x: Double, val y: Double, val rotation: Double)

/**
 * The roof as it is laid out, sent only when pvsapp's panel_layout is a layout file: each panel's
 * place, and the spacing of panels in a row ([w]) and of rows ([h]), which gives a panel's size.
 */
data class PanelMap(val w: Double, val h: Double, val spots: List<MapSpot>)

/** Panels facing different ways (pvsapp 0.4.9, src/pvsapp_groups.inc): each panel is compared with
 *  its own group. Sent only when the roof has more than one face; a panel in no group goes with
 *  the others left out ("Other panels"). */
data class PanelGroups(val names: List<String>, val of: Map<String, Int>) {
    fun groupOf(serial: String) = of[serial] ?: names.size
    fun name(i: Int) = names.getOrNull(i) ?: "Other panels"
    fun count(i: Int) = of.values.count { it == i }
}

/** Per panel, [pick] of the values of its group (the whole roof without [g]). */
fun groupStat(g: PanelGroups?, values: List<Pair<String, Double>>, pick: (List<Double>) -> Double?): Map<String, Double> {
    val by = values.groupBy { g?.groupOf(it.first) ?: 0 }.mapValues { (_, l) -> pick(l.map { it.second }) }
    return values.mapNotNull { (sn, _) -> by[g?.groupOf(sn) ?: 0]?.let { sn to it } }.toMap()
}

/** The middle value (upper middle for an even count, as everywhere in the app). */
fun middle(l: List<Double>): Double? = l.sorted().let { if (it.isEmpty()) null else it[it.size / 2] }

data class Panel(
    val serial: String, val state: String?, val reporting: Boolean,
    val kw: Double?, val todayKwh: Double?, val lastReport: Long?,
)

/**
 * What the PVS measures (pvsapp's "sources", src/pvsapp_sources.inc). A meter without current
 * clamps reads 0 forever: without a production meter pvsapp adds up the panels for solar, without
 * a consumption meter home use and the grid are unknown, a central inverter has no panels.
 * [showEverything] (show_everything in pvsapp.ini) shows every part anyway; [phoneCanChange]: a
 * phone paired for away from home may switch it from Settings (/api/mobile/setting). An older
 * pvsapp doesn't send these: then everything counts as measured, as before.
 */
data class Sources(
    val productionMeter: Boolean = true,
    val consumptionMeter: Boolean = true,
    val panels: Boolean = true,
    val solarFromPanels: Boolean = false,
    val showEverything: Boolean = false,
    val phoneCanChange: Boolean = false,
) {
    /** the PVS measures everything: Show everything changes nothing */
    val measuresAll: Boolean get() = productionMeter && consumptionMeter && panels

    val showHome: Boolean get() = consumptionMeter || showEverything
    val showPanels: Boolean get() = panels || showEverything
}

/** level: "critical", "warning" or "info". */
data class Alert(val level: String, val code: String, val title: String, val detail: String)

data class Summary(
    val api: Int,
    val now: Long,
    val utcOffsetS: Long,
    /** "ok", "connecting" or "offline" */
    val state: String,
    val liveAt: Long?,
    val lastError: String?,
    val live: Live?,
    val capacityKw: Double?,
    val lifetimeSolarKwh: Double?,
    val today: Energy?,
    val yesterday: Energy?,
    val thisMonth: Energy?,
    val thisYear: Energy?,
    /** Over the last 24 hours (key: when the data starts, unix seconds); null from an older pvsapp. */
    val last24h: Energy? = null,
    /** true while the panels report (the sun is up), false at night; null from an older pvsapp. */
    val daylight: Boolean? = null,
    val todayStart: Long,
    val yesterdayStart: Long,
    val curveToday: List<CurvePoint>,
    val curveYesterday: List<CurvePoint>,
    val panelsExpected: Int,
    val panelsReporting: Int,
    val layout: String,
    val panels: List<Panel>,
    val alerts: List<Alert>,
    /** The roof drawing (pvsapp 0.4.9 with a layout file), else null. */
    val map: PanelMap? = null,
    val sources: Sources = Sources(),
    /** Faces of the roof, when there is more than one (pvsapp 0.4.9). */
    val groups: PanelGroups? = null,
)

/** One bar of the history: a day ("2026-12-05"), month ("2026-12") or year ("2026"). */
data class Period(val key: String, val solarKwh: Double?, val homeKwh: Double?) {
    val gridKwh: Double? get() = if (solarKwh != null && homeKwh != null) homeKwh - solarKwh else null
}

data class History(val days: List<Period>, val months: List<Period>, val years: List<Period>) {
    /** Without a consumption meter home use isn't known: drop it (an old 0 from the meter would read as "used nothing"). */
    fun forSources(src: Sources): History =
        if (src.showHome) this else History(days.map { it.copy(homeKwh = null) }, months.map { it.copy(homeKwh = null) }, years.map { it.copy(homeKwh = null) })
}

private fun JSONObject.d(k: String): Double? = if (!has(k) || isNull(k)) null else optDouble(k).takeUnless { it.isNaN() }
private fun JSONObject.l(k: String): Long? = if (!has(k) || isNull(k)) null else optLong(k)
private fun JSONObject.s(k: String): String? = if (!has(k) || isNull(k)) null else optString(k)

private fun panelMap(pn: JSONObject): PanelMap? {
    val m = pn.optJSONObject("map") ?: return null
    val a = m.optJSONArray("panels") ?: return null
    val spots = (0 until a.length()).mapNotNull { i ->
        a.optJSONArray(i)?.let { r -> if (r.length() < 4) null else MapSpot(r.getString(0), r.getDouble(1), r.getDouble(2), r.getDouble(3)) }
    }
    val w = m.optDouble("w"); val h = m.optDouble("h")
    return if (spots.isEmpty() || !(w > 0) || !(h > 0)) null else PanelMap(w, h, spots)
}
private fun panelGroups(pn: JSONObject): PanelGroups? {
    val a = pn.optJSONObject("groups")?.optJSONArray("groups") ?: return null
    val names = mutableListOf<String>()
    val of = mutableMapOf<String, Int>()
    for (i in 0 until a.length()) {
        val g = a.optJSONObject(i) ?: continue
        val ps = g.optJSONArray("panels") ?: continue
        for (k in 0 until ps.length()) of.putIfAbsent(ps.getString(k), names.size)
        names += g.optString("name")
    }
    return if (names.size < 2) null else PanelGroups(names, of)
}
private fun JSONArray.d(i: Int): Double? = if (i >= length() || isNull(i)) null else optDouble(i).takeUnless { it.isNaN() }

private fun energy(o: JSONObject, name: String, key: String): Energy? {
    val e = o.optJSONObject(name) ?: return null
    return Energy(e.optString(key), e.d("solar_kwh"), e.d("home_kwh"), e.d("grid_kwh"))
}

private fun curve(a: JSONArray?): List<CurvePoint> =
    if (a == null) emptyList() else List(a.length()) { i -> a.getJSONArray(i).let { CurvePoint(it.getLong(0), it.d(1), it.d(2)) } }

fun parseSummary(text: String): Summary {
    val o = JSONObject(text)
    val st = o.getJSONObject("status")
    val cv = o.getJSONObject("curve")
    val pn = o.getJSONObject("panels")
    val list = pn.getJSONArray("list")
    val al = o.getJSONArray("alerts")
    return Summary(
        api = o.getInt("api"),
        now = o.getLong("now"),
        utcOffsetS = o.optLong("utc_offset_s"),
        state = st.optString("state", "offline"),
        liveAt = st.l("live_at"),
        lastError = st.s("last_error"),
        live = o.optJSONObject("live")?.let {
            Live(it.d("solar_kw"), it.d("home_kw"), it.d("grid_kw"), it.d("battery_kw"), it.d("battery_soc"))
        },
        capacityKw = o.d("capacity_kw"),
        lifetimeSolarKwh = o.d("lifetime_solar_kwh"),
        today = energy(o, "today", "date"),
        yesterday = energy(o, "yesterday", "date"),
        thisMonth = energy(o, "this_month", "month"),
        thisYear = energy(o, "this_year", "year"),
        last24h = energy(o, "last_24h", "from"),
        daylight = if (o.has("daylight") && !o.isNull("daylight")) o.getBoolean("daylight") else null,
        todayStart = cv.getLong("today_start"),
        yesterdayStart = cv.getLong("yesterday_start"),
        curveToday = curve(cv.optJSONArray("today")),
        curveYesterday = curve(cv.optJSONArray("yesterday")),
        panelsExpected = pn.optInt("expected"),
        panelsReporting = pn.optInt("reporting"),
        layout = pn.s("layout") ?: "",
        map = panelMap(pn),
        groups = panelGroups(pn),
        panels = List(list.length()) { i ->
            list.getJSONObject(i).let {
                Panel(it.getString("serial"), it.s("state"), it.optBoolean("reporting"), it.d("kw"), it.d("today_kwh"), it.l("last_report"))
            }
        },
        alerts = List(al.length()) { i ->
            al.getJSONObject(i).let { Alert(it.optString("level"), it.optString("code"), it.optString("title"), it.optString("detail")) }
        },
        sources = o.optJSONObject("sources")?.let {
            Sources(
                productionMeter = it.optBoolean("production_meter", true),
                consumptionMeter = it.optBoolean("consumption_meter", true),
                panels = it.optBoolean("panels", true),
                solarFromPanels = it.optString("solar") == "panels",
                showEverything = it.optBoolean("show_everything", false),
                phoneCanChange = it.optBoolean("phone_can_change", false),
            )
        } ?: Sources(),
    ).let { s ->
        // no home line without a consumption meter (an older pvsapp sends the PVS's, which is wrong then)
        if (s.sources.showHome) s
        else s.copy(curveToday = s.curveToday.map { it.copy(homeKw = null) }, curveYesterday = s.curveYesterday.map { it.copy(homeKw = null) })
    }
}

/**
 * /api/energy/monthly: months come from SunStrong's export ("history") and from pvsapp's own
 * meter readings ("own"); for each month the more complete one (more solar) is used, the same
 * rule as the dashboard.
 */
fun parseHistory(text: String): History {
    val o = JSONObject(text)
    val months = sortedMapOf<String, Period>()
    o.optJSONArray("history")?.let { a ->
        for (i in 0 until a.length()) a.getJSONArray(i).let { months[it.getString(0)] = Period(it.getString(0), it.d(1), it.d(2)) }
    }
    o.optJSONArray("own")?.let { a ->
        for (i in 0 until a.length()) a.getJSONArray(i).let {
            val m = it.getString(0)
            val solar = it.d(1)
            val cur = months[m]
            if (cur?.solarKwh == null || (solar != null && solar > cur.solarKwh + 0.05)) months[m] = Period(m, solar, it.d(2))
        }
    }
    val days = mutableListOf<Period>()
    o.optJSONArray("own_days")?.let { a ->
        for (i in 0 until a.length()) a.getJSONArray(i).let { days += Period(it.getString(0), it.d(1), it.d(2)) }
    }
    val years = months.values.groupBy { it.key.take(4) }.map { (y, ms) ->
        val solar = ms.mapNotNull { it.solarKwh }
        val home = ms.mapNotNull { it.homeKwh }
        Period(y, if (solar.isEmpty()) null else solar.sum(), if (home.isEmpty()) null else home.sum())
    }
    return History(days.sortedBy { it.key }, months.values.toList(), years.sortedBy { it.key })
}

/** One panel's power through a day: 10-minute averages, [t] = start of the bucket (unix seconds). */
data class PowerPoint(val t: Long, val kw: Double)

/** A panel on one day: its energy (null = no data that day) and its power curve. */
data class PanelDay(val serial: String, val kwh: Double?, val curve: List<PowerPoint>)

/** /api/mobile/day: one local day in detail. */
data class DayDetail(
    val date: String,
    val now: Long,
    val start: Long,
    val end: Long,
    val energy: Energy?,
    val curve: List<CurvePoint>,
    val panelsExpected: Int,
    val layout: String,
    val panels: List<PanelDay>,
    val map: PanelMap? = null,
    val groups: PanelGroups? = null,
) {
    /** As [History.forSources]: no home use without a consumption meter. */
    fun forSources(src: Sources): DayDetail =
        if (src.showHome) this
        else copy(energy = energy?.copy(homeKwh = null, gridKwh = null), curve = curve.map { it.copy(homeKw = null) })
}

fun parseDay(text: String): DayDetail {
    val o = JSONObject(text)
    val pn = o.getJSONObject("panels")
    val curves = mutableMapOf<String, MutableList<PowerPoint>>()
    pn.optJSONArray("curves")?.let { a ->
        for (i in 0 until a.length()) a.getJSONArray(i).let { r ->
            val kw = r.d(2) ?: return@let
            curves.getOrPut(r.getString(0)) { mutableListOf() } += PowerPoint(r.getLong(1), kw)
        }
    }
    val list = pn.getJSONArray("list")
    val panels = List(list.length()) { i -> list.getJSONArray(i).let { PanelDay(it.getString(0), it.d(1), curves[it.getString(0)].orEmpty()) } }
    // a panel with a curve but missing from the list (shouldn't happen): keep it anyway
    val extra = curves.keys.filter { k -> panels.none { it.serial == k } }.map { PanelDay(it, null, curves.getValue(it)) }
    return DayDetail(
        date = o.getString("date"),
        now = o.optLong("now"),
        start = o.getLong("start"),
        end = o.getLong("end"),
        energy = energy(o, "energy", "date"),
        curve = curve(o.getJSONObject("curve").optJSONArray("rows")),
        panelsExpected = pn.optInt("expected"),
        layout = pn.s("layout") ?: "",
        map = panelMap(pn),
        groups = panelGroups(pn),
        panels = (panels + extra).sortedBy { it.serial },
    )
}
