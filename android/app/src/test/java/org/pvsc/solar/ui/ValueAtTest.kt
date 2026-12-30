package org.pvsc.solar.ui

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

/** Reading a curve under the finger. */
class ValueAtTest {
    private val c = listOf(300L to 1.0, 900L to 2.0, 1500L to 4.0, 9000L to 3.0)

    @Test fun onAndBetweenPoints() {
        assertEquals(2.0, valueAt(c, 900)!!, 1e-9)
        assertEquals(1.5, valueAt(c, 600)!!, 1e-9)
        assertEquals(3.0, valueAt(c, 1200)!!, 1e-9)
    }

    @Test fun firstAndLastBucketReachTheirEdges() {
        assertEquals(1.0, valueAt(c, 0)!!, 1e-9)
        assertEquals(3.0, valueAt(c, 9300)!!, 1e-9)
        assertNull(valueAt(c, 9301))
        assertNull(valueAt(listOf(3000L to 1.0), 2699))
    }

    @Test fun nothingInAGap() {
        assertNull(valueAt(c, 5000))
        assertNull(valueAt(emptyList(), 5000))
    }

    @Test fun hourlyPointsAreJoined() =
        assertEquals(1.5, valueAt(listOf(0L to 1.0, 3600L to 2.0), 1800)!!, 1e-9)

    @Test fun hourlyDaysAreOneCurve() {
        assertEquals(1200L, gapFor(List(20) { it * 600L }))
        assertEquals(5400L, gapFor(List(12) { it * 3600L }))
        assertEquals(5400L, gapFor(List(5) { it * 3600L } + List(40) { 14400L + (it + 1) * 600L }))   // hourly until noon, then pvsapp's own
        assertEquals(1200L, gapFor(listOf(0L, 600L, 1200L, 4800L, 5400L, 6000L)))                      // one hour missing stays a gap
        assertEquals(1200L, gapFor(emptyList()))
    }
}
