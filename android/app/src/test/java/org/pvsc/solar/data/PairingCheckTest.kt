package org.pvsc.solar.data

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

/** The phone keeps one pairing: it must notice when that pairing is with another collector. */
class PairingCheckTest {
    private val home = "SG9tZSBjb2xsZWN0b3IncyBrZXkgZm9yIHRlc3RzIQ=="
    private val other = "Q2l0aGVyIGNvbGxlY3RvcidzIGtleSBmb3IgdGVzdHM="
    private val r = RemoteConfig("priv", home, "10.77.0.2", 51820, listOf("203.0.113.7"), "pvsapp on pi", 0L)

    private fun answer(remote: String?, key: String?) =
        """{"api":3,${if (remote != null) "\"remote\":$remote," else ""}${if (key != null) "\"server_public_key\":$key," else ""}"port":51820,"endpoints":["203.0.113.7"]}"""

    @Test fun sameCollector() {
        val i = parseEndpointsInfo(answer("true", "\"$home\""))
        assertEquals(listOf("203.0.113.7"), i.endpoints)
        assertNull(pairingProblem(r, i))
    }

    @Test fun otherCollector() {
        assertEquals(PairingProblem.OtherCollector, pairingProblem(r, parseEndpointsInfo(answer("true", "\"$other\""))))
    }

    @Test fun remoteOff() {
        val i = parseEndpointsInfo(answer("false", "null"))
        assertNull(i.serverPublicKey)
        assertEquals(PairingProblem.RemoteOff, pairingProblem(r, i))
    }

    @Test fun olderPvsappSaysNothing() {
        val i = parseEndpointsInfo(answer(null, null))
        assertNull(i.remoteOn)
        assertNull(pairingProblem(r, i))
        assertEquals(listOf("203.0.113.7"), parseEndpoints(answer(null, null)))
    }
}
