package org.pvsc.solar.data

import java.net.Inet4Address
import java.net.InetAddress
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

/** The home's IPv4 address through a mobile carrier's NAT64 prefix (RFC 6052). */
class Nat64Test {
    private val home = InetAddress.getByName("203.0.113.7") as Inet4Address

    @Test fun wellKnownPrefix() =
        assertEquals(InetAddress.getByName("64:ff9b::cb00:7107"), nat64Address(WELL_KNOWN_NAT64, 96, home))

    @Test fun carrierPrefix() =
        assertEquals(InetAddress.getByName("2001:db8:1:2::cb00:7107"), nat64Address(InetAddress.getByName("2001:db8:1:2::"), 96, home))

    @Test fun otherLengthsAreLeftAlone() = assertNull(nat64Address(InetAddress.getByName("2001:db8::"), 64, home))
}
