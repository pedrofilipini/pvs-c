package org.pvsc.solar.data

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import org.json.JSONObject
import org.pvsc.solar.ui.priceTyped
import org.pvsc.solar.ui.usd

/** Reads the made-up site in Fixtures, which uses exactly pvsapp's format. */
class ParseTest {
    @Test fun summary() {
        val s = parseSummary(Fixtures.summaryJson())
        assertEquals(1, s.api)
        assertEquals("ok", s.state)
        assertNotNull(s.live?.solarKw)
        assertNull(s.live?.batteryKw)              // no battery: JSON null, not NaN
        assertEquals(16, s.panelsExpected)
        assertEquals(15, s.panelsReporting)
        assertEquals(16, s.panels.size)
        assertEquals(1, s.panels.count { !it.reporting })
        assertNull(s.panels.first { !it.reporting }.todayKwh)
        assertEquals(144, s.curveYesterday.size)  // a full day of 10-minute buckets
        assertTrue(s.curveToday.all { it.t >= s.todayStart })
        assertEquals("panels_silent", s.alerts.single().code)
        assertNotNull(s.today?.solarKwh)
        assertEquals(true, s.daylight)
        assertEquals(-14.8, s.last24h?.gridKwh!!, 1e-9)
        // an older pvsapp sends neither: the widgets then stay in their day look
        val old = parseSummary(Fixtures.summaryJson().replace("\"daylight\":true", "\"x\":0"))
        assertNull(old.daylight)
    }

    @Test fun panelMap() {
        assertNull(parseSummary(Fixtures.summaryJson()).map)
        val o = org.json.JSONObject(Fixtures.summaryJson())
        o.getJSONObject("panels").put("map", org.json.JSONObject().put("w", 87.0).put("h", 139.0)
            .put("panels", org.json.JSONArray().put(org.json.JSONArray(listOf("99000000000001", 100.5, 200.0, 225.0)))))
        val m = parseSummary(o.toString()).map
        assertNotNull(m)
        assertEquals(87.0, m!!.w, 0.0)
        assertEquals(MapSpot("99000000000001", 100.5, 200.0, 225.0), m.spots.single())
    }

    @Test fun panelGroups() {
        assertNull(parseSummary(Fixtures.summaryJson()).groups)
        val o = org.json.JSONObject(Fixtures.summaryJson())
        fun grp(name: String, vararg sn: String) = org.json.JSONObject().put("name", name).put("panels", org.json.JSONArray(sn.toList()))
        o.getJSONObject("panels").put("groups", org.json.JSONObject().put("source", "auto")
            .put("groups", org.json.JSONArray().put(grp("Earlier panels", "A1", "A2")).put(grp("Later panels", "B1", "B2"))))
        val g = parseSummary(o.toString()).groups!!
        assertEquals(listOf("Earlier panels", "Later panels"), g.names)
        assertEquals(1, g.groupOf("B2"))
        assertEquals("Other panels", g.name(g.groupOf("C9")))
        // each panel against its own group's middle: the east face's 2 kWh is 100% there, not "low"
        val mid = groupStat(g, listOf("A1" to 2.0, "A2" to 2.2, "B1" to 3.0, "B2" to 3.1), ::middle)
        assertEquals(2.2, mid["A1"]!!, 0.0)
        assertEquals(3.1, mid["B1"]!!, 0.0)
        // no groups: the whole roof
        assertEquals(3.0, groupStat(null, listOf("A1" to 2.0, "A2" to 2.2, "B1" to 3.0, "B2" to 3.1), ::middle)["A1"]!!, 0.0)
    }

    @Test fun history() {
        val h = parseHistory(Fixtures.monthlyJson())
        assertTrue(h.months.size > 80)            // the export since 2019 plus own months
        assertEquals(h.months.sortedBy { it.key }, h.months)
        assertEquals("2019", h.years.first().key)
        assertTrue(h.days.isNotEmpty())
        assertNull(h.months.first().homeKwh)      // home use only from 2021 in the export
        // a year's solar is the sum of its months
        val y2020 = h.months.filter { it.key.startsWith("2020") }.sumOf { it.solarKwh ?: 0.0 }
        assertEquals(y2020, h.years.first { it.key == "2020" }.solarKwh!!, 0.001)
    }

    /** pvsapp's "money": the amounts as they are, a day priced with its month's rate; absent = off */
    @Test fun money() {
        assertNull(parseSummary(Fixtures.summaryJson()).money)
        assertTrue(parseHistory(Fixtures.monthlyJson()).months.all { it.worth == null })
        val m = parseSummary(
            JSONObject(Fixtures.summaryJson()).put("money", JSONObject("""{"mode":"list","setting":"list","has_list":true,"error":"","rate":0.13,
                "today":2.5,"yesterday":null,"this_month":14.1,"this_year":455.51,"total":1952.05,"bill":{"charges":84.83,"credit":14.1,"bill":70.73,"carry":0}}""")).toString()
        ).money!!
        assertTrue(m.on && m.hasList)
        assertEquals(14.1, m.thisMonth!!, 1e-9)
        assertEquals(70.73, m.bill!!.bill, 1e-9)
        assertFalse(Money().on)
        val h = parseHistory(
            JSONObject(Fixtures.monthlyJson()).put("money", JSONObject("""{"months":[["2026-05",0.12,80.5,null,null,null,null],["2026-06",0.1,40,90,40,50,0]],"years":[["2026",120.5]]}""")).toString()
        )
        val day = h.days.last()
        assertEquals(day.solarKwh!! * 0.1, day.worth!!, 1e-9)
        assertEquals(50.0, h.months.last { it.key == "2026-06" }.bill!!, 1e-9)
        assertNull(h.months.last { it.key == "2026-05" }.bill)
        assertEquals(120.5, h.years.last().worth!!, 1e-9)
    }

    @Test fun priceAsTyped() {
        assertEquals("0.17", priceTyped(" $0,17 "))
        assertEquals(".17", priceTyped(".17"))
        listOf("", "17", "0", "0.1.2", "-1", "abc", "1e-1").forEach { assertNull(it, priceTyped(it)) }
        assertEquals("$14.10", usd(14.1))
        assertEquals("$1,952", usd(1952.05))
        assertEquals("–", usd(null))
    }

    @Test fun day() {
        val d = parseDay(Fixtures.dayJson())
        assertEquals("2026-06-14", d.date)
        assertEquals(16, d.panels.size)
        assertEquals(144, d.curve.size)
        val silent = d.panels.single { it.kwh == null }
        assertTrue(silent.serial.endsWith("11") && silent.curve.isEmpty())
        d.panels.filter { it.kwh != null }.forEach { assertTrue(it.curve.size > 50) }
        // the panels together make about what the production meter measured
        val panels = d.panels.sumOf { it.kwh ?: 0.0 }
        assertTrue(panels > 0.8 * d.energy!!.solarKwh!! && panels < 1.02 * d.energy!!.solarKwh!!)
        // and the history shows the same day with the same total
        val h = parseHistory(Fixtures.monthlyJson()).days.single { it.key == "2026-06-14" }
        assertEquals(d.energy!!.solarKwh!!, h.solarKwh!!, 0.01)
    }

    @Test fun energyUnits() {
        val was = java.util.Locale.getDefault()
        java.util.Locale.setDefault(java.util.Locale.US)
        try {
            assertEquals("55.4" to "kWh", org.pvsc.solar.ui.kwhParts(55.4))
            assertEquals("1,281" to "kWh", org.pvsc.solar.ui.kwhParts(1281.2))
            assertEquals("23.0" to "MWh", org.pvsc.solar.ui.kwhParts(23_012.0))
            assertEquals("1,281 kWh", org.pvsc.solar.ui.kwh(1281.2))
        } finally {
            java.util.Locale.setDefault(was)
        }
    }

    @Test fun addresses() {
        assertEquals("http://192.168.1.20:8080", normalizeAddress(" 192.168.1.20 "))
        assertEquals("http://pvs.local:8099", normalizeAddress("pvs.local:8099/"))
        assertEquals("http://host:80", normalizeAddress("http://host:80"))
        assertNull(normalizeAddress(""))
        assertNull(normalizeAddress("not an address"))
    }

    /** made-up keys and addresses; same shape as pvsapp's /api/remote/pair answer */
    @Test fun remotePairing() {
        val answer = """{"api":1,"server_public_key":"AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA=","tunnel_ip":"10.77.0.2",
            "name":"pvsapp on raspberrypi","port":51820,"endpoints":["home.example.org","203.0.113.7"]}"""
        val c = parsePairAnswer(answer, "BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB=", 1000L)
        assertEquals("10.77.0.2", c.tunnelIp)
        assertEquals(51820, c.port)
        assertEquals(listOf("home.example.org", "203.0.113.7"), c.endpoints)
        // stored and read back unchanged
        assertEquals(c, parseRemoteConfig(c.toJson()))
        assertEquals(listOf("198.51.100.9"), parseEndpoints("""{"api":1,"port":51820,"endpoints":["198.51.100.9"]}"""))
        // base64 keys carry + / =, which must survive the query string
        assertEquals("/api/remote/pair?pub=a%2Bb%2Fc%3D&name=Pixel+9&mac=x-y_z",
            pairPath("a+b/c=", "Pixel 9", "x-y_z"))
    }
}
