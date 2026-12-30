package org.pvsc.solar.data

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertThrows
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.pvsc.solar.FakePvs
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config

/** Reading the PVS itself, and when that is done instead of pvsapp. */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35])
class PvsTest {
    private val pvs = PvsConfig("192.168.1.50", "ZT000000000000A1B2C")

    @Test fun pvsappComesFirst() {
        assertEquals(emptyList<Source>(), sourceOrder(null, false, null, false))
        assertEquals(listOf(Source.Pvsapp), sourceOrder("http://a:8080", false, null, false))
        assertEquals(listOf(Source.Pvs), sourceOrder(null, false, pvs, false))
        assertEquals(listOf(Source.Pvsapp, Source.Pvs), sourceOrder("http://a:8080", false, pvs, false))
    }

    @Test fun aPairedPhoneReadsThePvsOnlyWhenChosen() {
        assertEquals(listOf(Source.Pvsapp), sourceOrder("http://a:8080", true, pvs, false))
        assertEquals(listOf(Source.Pvs), sourceOrder("http://a:8080", true, pvs, true))
    }

    @Test fun addressesTyped() {
        assertEquals("192.168.1.50", pvsHost(" https://192.168.1.50/ "))
        assertEquals("pvs.local", pvsHost("pvs.local"))
        assertNull(pvsHost("192.168.1.50:80 80"))
        assertNull(pvsHost(""))
    }

    @Test fun readsAndLogsInAgainWhenTheSessionEnds() = FakePvs().use { f ->
        val c = PvsClient(f.base)
        val s = c.read(f.serial)
        assertTrue(s.onlyLive)
        assertEquals(3.25, s.live!!.solarKw!!, 1e-9)
        assertEquals(1.1, s.live!!.homeKw!!, 1e-9)
        assertEquals(-2.15, s.live!!.gridKw!!, 1e-9)
        assertNull(s.live!!.batterySoc)
        assertEquals(12345.6, s.lifetimeSolarKwh!!, 1e-9)
        assertEquals(listOf(0.25, 0.24, 0.23), s.panels.map { it.kw })
        assertEquals("an old report doesn't count as now", listOf(true, true, false), s.panels.map { it.reporting })
        assertEquals(4100.5, s.panels[0].lifetimeKwh!!, 1e-9)
        assertTrue(s.sources.showPanels)
        f.session = "two"
        f.solarKw = "3.5"
        assertEquals(3.5, c.read(f.serial).live!!.solarKw!!, 1e-9)
        assertEquals(2, f.asked.count { it == "/auth?login" })
        assertEquals("devices are asked for once a minute, not each time", 1, f.asked.count { "inverter" in it })
    }

    @Test fun anotherHomesPvsIsNotLoggedInTo() = FakePvs(serial = "ZT000000000000ZZZZZ").use { f ->
        assertThrows(OtherPvsException::class.java) { PvsClient(f.base).read(pvs.serial) }
        assertEquals(listOf("/vars?name=/sys/info/serialnum"), f.asked.toList())
    }

    @Test fun widgetsFollowTheSource() {
        val p = org.robolectric.RuntimeEnvironment.getApplication().getSharedPreferences("w", 0)
        assertNull(pvsOnly(p))
        savePvs(p, pvs)
        assertEquals(pvs, pvsOnly(p))
        p.edit().putString("address", "http://a:8080").commit()
        assertNull(pvsOnly(p))
        p.edit().putBoolean("pvs_chosen", true).commit()
        assertEquals(pvs, pvsOnly(p))
        FakePvs().use { f -> saveForWidget(p, PvsClient(f.base).read(f.serial), 5_000) }
        val (s, at) = loadForWidget(p)!!
        assertEquals(5_000L, at)
        assertEquals(3.25, s.live!!.solarKw!!, 1e-9)
        assertEquals(1.1, s.live!!.homeKw!!, 1e-9)
        assertTrue(s.sources.showHome)
    }

    @Test fun metersWithoutClamps() {
        val live = mapOf("/sys/livedata/pv_p" to "0.0", "/sys/livedata/net_p" to "-1.0", "/sys/livedata/site_load_p" to "-1.0", "/sys/livedata/pv_en" to "0.0")
        fun meters(p: String, c: String) = mapOf(
            "/sys/devices/meter/0/sn" to "PVS6M00000000p", "/sys/devices/meter/0/netLtea3phsumKwh" to p,
            "/sys/devices/meter/1/sn" to "PVS6M00000000c", "/sys/devices/meter/1/netLtea3phsumKwh" to c,
        )
        val panels = mapOf(
            "/sys/devices/inverter/0/sn" to "E00000000000001", "/sys/devices/inverter/1/sn" to "E00000000000002",
            "/sys/devices/inverter/0/p3phsumKw" to "1.5", "/sys/devices/inverter/0/msmtEps" to "2026-06-14T18:00:00Z", "/sys/devices/inverter/0/ltea3phsumKwh" to "100",
            "/sys/devices/inverter/1/p3phsumKw" to "0.9", "/sys/devices/inverter/1/msmtEps" to "2026-06-13T18:00:00Z", "/sys/devices/inverter/1/ltea3phsumKwh" to "50",
        )
        val now = java.time.Instant.parse("2026-06-14T18:05:00Z").epochSecond
        // no production meter: the panels that report, and home = panels + grid
        val a = pvsSummary(live, pvsDevices(meters("0.0", "-5.0"), panels, now), now)
        assertEquals(1.5, a.live!!.solarKw!!, 1e-9)
        assertEquals(0.5, a.live!!.homeKw!!, 1e-9)
        assertEquals(150.0, a.lifetimeSolarKwh!!, 1e-9)
        // no home-use meter: no home or grid
        val b = pvsSummary(live, pvsDevices(meters("9.0", "0.0"), panels, now), now)
        assertNull(b.live!!.homeKw)
        assertNull(b.live!!.gridKw)
        assertTrue(!b.sources.showHome)
    }
}
