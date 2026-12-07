package org.pvsc.solar.ui

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import org.pvsc.solar.data.Live

/** Systems without a consumption meter: home and grid must read "–", never a made-up figure. */
class HomeMeterTest {
    private fun live(s: Double?, h: Double?, g: Double?) = Live(s, h, g, null, null)

    @Test fun missingHome() {
        assertFalse(homeMeasured(live(3.41, null, 0.0)))
        assertEquals("Producing 3.41 kW. This system doesn't measure home use.", headline(live(3.41, null, 0.0)))
    }

    @Test fun zeroHomeAndGridWhileProducing() {
        assertFalse(homeMeasured(live(3.41, 0.0, 0.0)))
    }

    @Test fun realReadings() {
        assertTrue(homeMeasured(live(3.41, 0.8, -2.61)))
        assertTrue(homeMeasured(live(0.0, 0.0, 0.0)))          // night, idle: nothing to contradict
        assertEquals("Solar covers everything your home uses and sends 2.61 kW to the grid.", headline(live(3.41, 0.8, -2.61)))
    }

    @Test fun todayHome() {
        assertNull(homeKwhMeasured(9.0, null))
        assertNull(homeKwhMeasured(9.0, 0.0))
        assertEquals(12.3, homeKwhMeasured(9.0, 12.3)!!, 1e-9)
    }
}
