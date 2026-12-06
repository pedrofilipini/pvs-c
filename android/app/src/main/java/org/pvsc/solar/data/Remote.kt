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
        List(eps.length()) { eps.getString(it) }, o.optString("name").ifEmpty { null }, o.optLong("paired_at"),
    )
}

/** pvsapp's answer to /api/remote/pair, plus the key made on the phone. */
fun parsePairAnswer(text: String, privateKey: String, now: Long): RemoteConfig {
    val o = JSONObject(text)
    val eps = o.optJSONArray("endpoints") ?: JSONArray()
    return RemoteConfig(
        privateKey, o.getString("server_public_key"), o.getString("tunnel_ip"), o.getInt("port"),
        List(eps.length()) { eps.getString(it) }, o.optString("name").ifEmpty { null }, now,
    )
}

/** /api/mobile/endpoints: home's current public names/addresses. */
fun parseEndpoints(text: String): List<String> {
    val a = JSONObject(text).optJSONArray("endpoints") ?: return emptyList()
    return List(a.length()) { a.getString(it) }
}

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
        /** Starts towards the first of [RemoteConfig.endpoints] (from [first]) that resolves. */
        fun start(c: RemoteConfig, first: Int = 0): RemoteTunnel {
            var lastError: Exception = IllegalStateException("No internet address for home is known yet.")
            for (k in c.endpoints.indices) {
                val host = c.endpoints[(first + k) % c.endpoints.size]
                val ip = try {
                    InetAddress.getAllByName(host).let { all -> all.firstOrNull { it is Inet4Address } ?: all.first() }
                } catch (e: Exception) { lastError = e; continue }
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
