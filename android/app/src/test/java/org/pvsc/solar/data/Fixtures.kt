package org.pvsc.solar.data

import org.json.JSONArray
import org.json.JSONObject
import java.time.LocalDate
import java.time.YearMonth
import java.time.ZoneOffset
import kotlin.math.PI
import kotlin.math.cos
import kotlin.math.max
import kotlin.math.sin

/**
 * A made-up site in exactly the format pvsapp sends (/api/mobile/summary and
 * /api/energy/monthly, see docs/APP.md): 16 panels of 400 W, one of them silent, on
 * 15 June 2026 at 13:30 UTC. Nothing here comes from a real installation, so tests and
 * screenshots can be published. Deterministic: the same numbers every run.
 */
object Fixtures {
    private const val PANELS = 16
    private const val SILENT = 11                     // panel ...11 sends no data
    private val day: LocalDate = LocalDate.of(2026, 6, 15)
    private val todayStart = day.atStartOfDay().toEpochSecond(ZoneOffset.UTC)
    private val yesterdayStart = todayStart - 86400
    private val now = todayStart + 13 * 3600 + 1800

    private fun serial(i: Int) = "9900000000000" + "%02d".format(i)

    /** Solar power of a fair summer day (kW) at [h] hours after midnight; [clouds] dents it. */
    private fun solarKw(h: Double, clouds: Double): Double {
        if (h < 5.5 || h > 20.5) return 0.0
        val sun = sin(PI * (h - 5.5) / 15.0)
        val dent = 1 - clouds * (0.5 + 0.5 * sin(h * 2.3)) * (0.5 + 0.5 * cos(h * 0.9))
        return 5.6 * sun * sun * max(dent, 0.15)
    }

    /** Home use (kW): a base load with breakfast and evening peaks. */
    private fun homeKw(h: Double): Double =
        0.35 + 0.9 * bump(h, 7.5, 0.8) + 1.4 * bump(h, 19.0, 1.5) + 0.15 * (0.5 + 0.5 * sin(h * 5.0))

    private fun bump(h: Double, at: Double, width: Double): Double {
        val d = (h - at) / width
        return if (d * d > 9) 0.0 else kotlin.math.exp(-d * d)
    }

    private fun r(v: Double, d: Int = 3): Double = Math.round(v * Math.pow(10.0, d.toDouble())) / Math.pow(10.0, d.toDouble())

    private fun curve(start: Long, until: Long, clouds: Double): JSONArray {
        val a = JSONArray()
        var t = start
        while (t < until) {
            val h = (t - start + 300) / 3600.0
            a.put(JSONArray().put(t).put(r(solarKw(h, clouds))).put(r(homeKw(h))))
            t += 600
        }
        return a
    }

    private fun kwh(curve: JSONArray, col: Int): Double =
        (0 until curve.length()).sumOf { curve.getJSONArray(it).getDouble(col) / 6.0 }

    private fun energy(keyName: String, key: String, solar: Double, home: Double) = JSONObject()
        .put(keyName, key).put("solar_kwh", r(solar, 2)).put("home_kwh", r(home, 2)).put("grid_kwh", r(home - solar, 2))

    /** Today so far: the same numbers in the summary and in the history. */
    private fun todayCurve() = curve(todayStart, now + 1, clouds = 0.15)

    /** Yesterday: a cloudier day, the same in the summary, the history and the day screen. */
    private fun yesterdayCurve() = curve(yesterdayStart, todayStart, clouds = 0.55)

    fun summaryJson(): String {
        val today = todayCurve()
        val yesterday = yesterdayCurve()
        val nowH = (now - todayStart) / 3600.0
        val solarNow = solarKw(nowH, 0.15)
        val homeNow = homeKw(nowH)
        val solarToday = kwh(today, 1)
        val homeToday = kwh(today, 2)

        val list = JSONArray()
        for (i in 1..PANELS) {
            val share = share(i)
            val p = JSONObject().put("serial", serial(i))
            if (i == SILENT) {
                p.put("state", "error").put("reporting", false).put("kw", JSONObject.NULL)
                    .put("today_kwh", JSONObject.NULL).put("last_report", JSONObject.NULL)
            } else {
                p.put("state", "working").put("reporting", true).put("kw", r(solarNow * share, 6))
                    .put("today_kwh", r(solarToday * share, 6)).put("last_report", now - 270)
            }
            list.put(p)
        }
        val layout = (0 until 4).joinToString(" / ") { row -> (1..4).joinToString(" ") { "%02d".format(row * 4 + it) } }

        return JSONObject()
            .put("api", 1).put("now", now).put("utc_offset_s", 0)
            .put("status", JSONObject().put("state", "ok").put("pvs", "connected").put("live_at", now)
                .put("polled_at", "2026-06-15T13:29:41.000000+00:00").put("last_error", JSONObject.NULL))
            .put("live", JSONObject().put("solar_kw", r(solarNow, 6)).put("home_kw", r(homeNow, 6))
                .put("grid_kw", r(homeNow - solarNow, 6)).put("battery_kw", JSONObject.NULL).put("battery_soc", JSONObject.NULL))
            .put("capacity_kw", PANELS * 0.4)
            .put("lifetime_solar_kwh", 31250.4)
            .put("today", energy("date", "2026-06-15", solarToday, homeToday))
            .put("yesterday", energy("date", "2026-06-14", kwh(yesterday, 1), kwh(yesterday, 2)))
            .put("this_month", energy("month", "2026-06", 412.6, 251.9))
            .put("this_year", energy("year", "2026", 3810.2, 2655.0))
            .put("last_24h", JSONObject().put("from", now - 86400).put("solar_kwh", 24.6).put("home_kwh", 9.8).put("grid_kwh", -14.8))
            .put("daylight", true)
            .put("curve", JSONObject().put("bucket_s", 600).put("today_start", todayStart).put("yesterday_start", yesterdayStart)
                .put("columns", JSONArray(listOf("t", "solar_kw", "home_kw"))).put("today", today).put("yesterday", yesterday))
            .put("panels", JSONObject().put("expected", PANELS).put("registered", PANELS).put("reporting", PANELS - 1)
                .put("layout", layout).put("list", list))
            .put("alerts", JSONArray().put(JSONObject().put("level", "warning").put("code", "panels_silent")
                .put("title", "1 of 16 panels is not reporting").put("detail", "No recent data from: 000011.")))
            .toString()
    }

    /** Each panel's share of the site's production, with small steady differences. */
    private fun share(i: Int) = 1.0 / (PANELS - 1) * (0.92 + 0.012 * ((i * 7) % 11))

    /** Panels 03 and 04 are shaded by a tree until mid-morning. */
    private fun shade(i: Int, h: Double) = if ((i == 3 || i == 4) && h < 10.5) 0.35 + 0.65 * max(0.0, (h - 7.0) / 3.5) else 1.0

    /** /api/mobile/day for yesterday (14 June 2026): every panel's curve; panel 11 has none. */
    fun dayJson(): String {
        val c = yesterdayCurve()
        val list = JSONArray()
        val curves = JSONArray()
        for (i in 1..PANELS) {
            if (i == SILENT) { list.put(JSONArray().put(serial(i)).put(JSONObject.NULL)); continue }
            var e = 0.0
            for (k in 0 until c.length()) {
                val row = c.getJSONArray(k)
                val t = row.getLong(0)
                val solar = row.getDouble(1)
                if (solar <= 0.0) continue
                val kw = r(solar * share(i) * shade(i, (t - yesterdayStart + 300) / 3600.0), 4)
                e += kw / 6
                curves.put(JSONArray().put(serial(i)).put(t).put(kw))
            }
            list.put(JSONArray().put(serial(i)).put(r(e, 4)))
        }
        val layout = (0 until 4).joinToString(" / ") { row -> (1..4).joinToString(" ") { "%02d".format(row * 4 + it) } }
        return JSONObject()
            .put("api", 1).put("now", now).put("utc_offset_s", 0).put("date", "2026-06-14")
            .put("start", yesterdayStart).put("end", todayStart)
            .put("energy", energy("date", "2026-06-14", kwh(c, 1), kwh(c, 2)))
            .put("curve", JSONObject().put("bucket_s", 600).put("columns", JSONArray(listOf("t", "solar_kw", "home_kw"))).put("rows", c))
            .put("panels", JSONObject().put("expected", PANELS).put("layout", layout)
                .put("columns", JSONArray(listOf("serial", "kwh"))).put("list", list)
                .put("curve_columns", JSONArray(listOf("serial", "t", "kw"))).put("curves", curves))
            .toString()
    }

    /** Monthly solar (kWh) for a month: more in summer, a little variation between years. */
    private fun monthSolar(ym: YearMonth): Double =
        r(560 + 330 * cos(2 * PI * (ym.monthValue - 6.5) / 12) + 25 * sin(ym.year * 1.7 + ym.monthValue), 2)

    private fun monthHome(ym: YearMonth): Double =
        r(520 + 160 * cos(2 * PI * (ym.monthValue - 1) / 12) + 20 * cos(ym.year * 0.9 + ym.monthValue), 2)

    fun monthlyJson(): String {
        // an export from installation (April 2019) to the end of 2025, home use only from 2021
        val history = JSONArray()
        var ym = YearMonth.of(2019, 4)
        while (ym <= YearMonth.of(2025, 12)) {
            val home: Any = if (ym.year >= 2021) monthHome(ym) else JSONObject.NULL
            val grid: Any = if (ym.year >= 2021) r(monthHome(ym) - monthSolar(ym), 2) else JSONObject.NULL
            history.put(JSONArray().put(ym.toString()).put(monthSolar(ym)).put(home).put(grid).put("export.csv"))
            ym = ym.plusMonths(1)
        }
        // pvsapp's own months for 2026, the current one so far
        val own = JSONArray()
        for (m in 1..6) {
            val k = YearMonth.of(2026, m)
            val f = if (m == 6) 0.47 else 1.0
            own.put(JSONArray().put(k.toString()).put(r(monthSolar(k) * f, 2)).put(r(monthHome(k) * f, 2))
                .put(k.atDay(1).atStartOfDay().toEpochSecond(ZoneOffset.UTC)).put(k.atEndOfMonth().atTime(23, 59).toEpochSecond(ZoneOffset.UTC)))
        }
        // days: 20 May to today, with the collector off from 1 to 4 June
        val days = JSONArray()
        var d = LocalDate.of(2026, 5, 20)
        var i = 0
        while (!d.isAfter(day)) {
            if (d.isBefore(LocalDate.of(2026, 6, 1)) || d.isAfter(LocalDate.of(2026, 6, 4))) {
                val solar = if (d == day) r(kwh(todayCurve(), 1), 2) else if (d == day.minusDays(1)) r(kwh(yesterdayCurve(), 1), 2) else r(24 + 9 * sin(i * 1.3) * cos(i * 0.4), 2)
                val home = if (d == day) r(kwh(todayCurve(), 2), 2) else if (d == day.minusDays(1)) r(kwh(yesterdayCurve(), 2), 2) else r(15 + 4 * cos(i * 0.8), 2)
                val t0 = d.atStartOfDay().toEpochSecond(ZoneOffset.UTC)
                days.put(JSONArray().put(d.toString()).put(solar).put(home).put(t0).put(t0 + 86399))
            }
            d = d.plusDays(1)
            i++
        }
        val years = JSONArray().put(JSONArray().put("2026").put(3810.2).put(2655.0).put(1767225600L).put(now))
        return JSONObject()
            .put("history_columns", JSONArray(listOf("month", "solar_kwh", "home_kwh", "grid_kwh", "source"))).put("history", history)
            .put("own_columns", JSONArray(listOf("month", "solar_kwh", "home_kwh", "first", "last"))).put("own", own)
            .put("own_days_columns", JSONArray(listOf("day", "solar_kwh", "home_kwh", "first", "last"))).put("own_days", days)
            .put("own_years_columns", JSONArray(listOf("year", "solar_kwh", "home_kwh", "first", "last"))).put("own_years", years)
            .toString()
    }
}
