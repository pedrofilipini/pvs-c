package org.pvsc.solar.data

import android.content.SharedPreferences
import androidx.core.content.edit
import org.json.JSONArray
import org.json.JSONObject
import java.net.Inet4Address
import java.net.InetAddress
import java.net.URLEncoder

/**
 * Remote access: this phone's WireGuard identity at home, from pairing with the dashboard's
 * "Add a phone" code. The private key is made on the phone and never leaves it (the app is
 * excluded from backups for the same reason).
 */
data class RemoteConfig(
    val privateKey: String,
    val serverPublicKey: String,
    val tunnelIp: String,
    val port: Int,
    /** Where home answers from the internet: names or addresses, without the port. */
    val endpoints: List<String>,
    /** The collector's name ("pvsapp on pi"), for display. */
    val name: String?,
    /** Phone time (ms) of the pairing. */
    val pairedAt: Long,
)

fun RemoteConfig.toJson(): String = JSONObject()
    .put("private_key", privateKey).put("server_public_key", serverPublicKey).put("tunnel_ip", tunnelIp)
    .put("port", port).put("endpoints", JSONArray(endpoints)).put("name", name).put("paired_at", pairedAt)
    .toString()

fun parseRemoteConfig(text: String): RemoteConfig {
    val o = JSONObject(text)
    val eps = o.getJSONArray("endpoints")
    return RemoteConfig(
        o.getString("private_key"), o.getString("server_public_key"), o.getString("tunnel_ip"), o.getInt("port"),
        List(eps.length()) { eps.getString(it) }, (if (o.isNull("name")) "" else o.optString("name")).takeUnless { it.isEmpty() || it == "null" }, o.optLong("paired_at"),
    )
}

/** pvsapp's answer to /api/remote/pair, plus the key made on the phone. */
fun parsePairAnswer(text: String, privateKey: String, now: Long): RemoteConfig {
    val o = JSONObject(text)
    val eps = o.optJSONArray("endpoints") ?: JSONArray()
    return RemoteConfig(
        privateKey, o.getString("server_public_key"), o.getString("tunnel_ip"), o.getInt("port"),
        List(eps.length()) { eps.getString(it) }, (if (o.isNull("name")) "" else o.optString("name")).takeUnless { it.isEmpty() || it == "null" }, now,
    )
}

/** /api/mobile/endpoints: home's current public names/addresses. */
fun parseEndpoints(text: String): List<String> = parseEndpointsInfo(text).endpoints

/**
 * /api/mobile/endpoints in full. [remoteOn] and [serverPublicKey] are null from a pvsapp
 * older than 2026-12-07, which doesn't say them.
 */
data class EndpointsInfo(val endpoints: List<String>, val remoteOn: Boolean?, val serverPublicKey: String?)

fun parseEndpointsInfo(text: String): EndpointsInfo {
    val o = JSONObject(text)
    val a = o.optJSONArray("endpoints")
    return EndpointsInfo(
        if (a == null) emptyList() else List(a.length()) { a.getString(it) },
        if (o.has("remote")) o.optBoolean("remote") else null,
        o.optString("server_public_key").takeIf { it.isNotEmpty() && it != "null" },
    )
}

/** Why this phone's pairing won't work with its collector. */
enum class PairingProblem {
    /** The collector has remote access turned off. */
    RemoteOff,
}

/** Compares this phone's pairing [r] with what its collector says; null = fine or can't tell. */
fun pairingProblem(r: RemoteConfig, info: EndpointsInfo): PairingProblem? =
    if (info.remoteOn == false && !isOtherCollector(r, info)) PairingProblem.RemoteOff else null

/**
 * The pvsapp that answered isn't the one [r] is paired with: at another place, the home address
 * can belong to someone else's collector (most home networks use the same addresses). The app
 * then goes through the tunnel instead. A pvsapp with Away from home off, or older than
 * 2026-12-07, doesn't say its key: then nothing can be told.
 */
fun isOtherCollector(r: RemoteConfig, info: EndpointsInfo): Boolean =
    info.serverPublicKey != null && info.serverPublicKey != r.serverPublicKey

fun pairPath(pub: String, name: String, mac: String): String {
    fun e(s: String) = URLEncoder.encode(s, "UTF-8")
    return "/api/remote/pair?pub=${e(pub)}&name=${e(name)}&mac=${e(mac)}"
}

fun loadRemote(prefs: SharedPreferences): RemoteConfig? =
    prefs.getString("remote_json", null)?.let { runCatching { parseRemoteConfig(it) }.getOrNull() }

fun saveRemote(prefs: SharedPreferences, c: RemoteConfig?) =
    prefs.edit { if (c == null) remove("remote_json") else putString("remote_json", c.toJson()) }

/**
 * The tunnel itself, in the Go library (pvs-c/remote/mobile, wireguard-go in userspace: no VPN
 * permission, nothing changes for other apps). While it runs, http://127.0.0.1:[localPort]
 * reaches pvsapp at home. Call from a background thread.
 */
class RemoteTunnel private constructor(private val t: org.pvsc.solar.tunnel.remote.Tunnel, val endpoint: String) {
    val localPort: Int get() = t.localPort().toInt()
    val base: String get() = "http://127.0.0.1:$localPort"
    /** Unix time of the last handshake with home, 0 if none yet. */
    val lastHandshake: Long get() = t.lastHandshake()
    fun stop() = t.stop()

    companion object {
        /** Starts towards the first of [RemoteConfig.endpoints] (from [first]) that resolves; [net]: see [netState]. */
        fun start(c: RemoteConfig, first: Int = 0, net: NetState? = null): RemoteTunnel {
            var lastError: Exception = IllegalStateException("No internet address for home is known yet.")
            for (k in c.endpoints.indices) {
                val host = c.endpoints[(first + k) % c.endpoints.size]
                var ip = try {
                    InetAddress.getAllByName(host).let { all -> all.firstOrNull { it is Inet4Address } ?: all.first() }
                } catch (e: Exception) { lastError = e; continue }
                // a mobile connection without IPv4 (it happens: the phone shows 4G and the browser
                // works over IPv6) reaches an IPv4 home through the carrier's NAT64: the prefix
                // Android found, else the well-known 64:ff9b::/96 (T-Mobile and most IPv6-only
                // carriers; Android only looks for one when it sees an IPv6-only network)
                if (ip is Inet4Address && net != null && !net.ipv4 && net.ipv6)
                    (if (net.nat64 != null) nat64Address(net.nat64.address, net.nat64.prefixLength, ip)
                     else nat64Address(WELL_KNOWN_NAT64, 96, ip))?.let { ip = it }
                val ep = if (ip is Inet4Address) "${ip.hostAddress}:${c.port}" else "[${ip.hostAddress}]:${c.port}"
                return RemoteTunnel(org.pvsc.solar.tunnel.remote.Remote.start(c.privateKey, c.serverPublicKey, ep, c.tunnelIp), ep)
            }
            throw lastError
        }

        /** A new key pair (private, public) and the pairing proof for [secret]. */
        fun newIdentity(secret: String): Triple<String, String, String> {
            val kp = org.pvsc.solar.tunnel.remote.Remote.newKeyPair()
            return Triple(kp.private, kp.public, org.pvsc.solar.tunnel.remote.Remote.mac(secret, kp.public))
        }
    }
}

/**
 * /api/mobile/endpoints with this phone's public key, so pvsapp knows the phone is still in use
 * even when it only ever connects at home (the dashboard points out phones not seen for a month).
 */
/**
 * /api/mobile/setting to change a setting on the collector ("show_everything": "1" or "0";
 * "electricity_price": "off", "average", "0.17" or "list"), signed with the key this phone and
 * pvsapp share since pairing (pvsapp checks it; the key never travels).
 */
fun settingPath(r: RemoteConfig, name: String, value: String, nowS: Long = System.currentTimeMillis() / 1000): String {
    val pub = org.pvsc.solar.tunnel.remote.Remote.publicKey(r.privateKey)
    val mac = org.pvsc.solar.tunnel.remote.Remote.pairMac(r.privateKey, r.serverPublicKey, "setting\n$name\n$value\n$nowS")
    fun enc(s: String) = java.net.URLEncoder.encode(s, "UTF-8")
    return "/api/mobile/setting?name=$name&value=${enc(value)}&t=$nowS&pub=${enc(pub)}&mac=${enc(mac)}"
}

fun endpointsPath(r: RemoteConfig): String {
    val pub = runCatching { org.pvsc.solar.tunnel.remote.Remote.publicKey(r.privateKey) }.getOrNull()
    return if (pub.isNullOrEmpty()) "/api/mobile/endpoints"
    else "/api/mobile/endpoints?pub=" + java.net.URLEncoder.encode(pub, "UTF-8")
}
