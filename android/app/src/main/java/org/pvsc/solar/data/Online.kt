package org.pvsc.solar.data

import android.content.Context
import android.net.ConnectivityManager
import android.net.NetworkCapabilities

/**
 * False when the phone has no network that reaches the internet at all (Wi-Fi off and no
 * mobile data, airplane mode, no signal). Then nothing can reach the collector, and the app
 * says so instead of blaming the collector or the pairing.
 */
fun isOnline(ctx: Context): Boolean {
    val cm = ctx.getSystemService(ConnectivityManager::class.java) ?: return true
    val n = cm.activeNetwork ?: return false
    return cm.getNetworkCapabilities(n)?.hasCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET) ?: false
}

/** What the phone's current network offers: for the tunnel's log, and to reach home over NAT64. */
data class NetState(val iface: String?, val ipv4: Boolean, val ipv6: Boolean, val nat64: android.net.IpPrefix?) {
    override fun toString() = "network ${iface ?: "?"}: IPv4 ${if (ipv4) "yes" else "no"}, IPv6 ${if (ipv6) "yes" else "no"}" +
        (nat64?.let { ", NAT64 $it" } ?: "")
}

/** null when the phone has no network at all. */
fun netState(ctx: Context): NetState? {
    val cm = ctx.getSystemService(ConnectivityManager::class.java) ?: return null
    val n = cm.activeNetwork ?: return null
    val lp = cm.getLinkProperties(n) ?: return NetState(null, ipv4 = false, ipv6 = false, nat64 = null)
    return NetState(
        lp.interfaceName,
        ipv4 = lp.routes.any { it.isDefaultRoute && it.destination.address is java.net.Inet4Address },
        ipv6 = lp.linkAddresses.any { it.address is java.net.Inet6Address && !it.address.isLinkLocalAddress },
        nat64 = if (android.os.Build.VERSION.SDK_INT >= 30) lp.nat64Prefix else null,
    )
}

/**
 * An IPv4 address written into a /96 NAT64 prefix (RFC 6052), e.g. 64:ff9b::/96 and
 * 203.0.113.7 → 64:ff9b::cb00:7107: how an IPv6-only mobile connection reaches an IPv4 home.
 * null for other prefix lengths (rare).
 */
fun nat64Address(prefix: java.net.InetAddress, prefixLength: Int, v4: java.net.Inet4Address): java.net.InetAddress? {
    if (prefixLength != 96 || prefix !is java.net.Inet6Address) return null
    val b = prefix.address.copyOf(16)
    System.arraycopy(v4.address, 0, b, 12, 4)
    return java.net.InetAddress.getByAddress(b)
}

/** RFC 6052's well-known NAT64 prefix, 64:ff9b::/96. */
val WELL_KNOWN_NAT64: java.net.InetAddress by lazy { java.net.InetAddress.getByName("64:ff9b::") }
