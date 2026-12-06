package org.pvsc.solar.data

import java.io.IOException
import java.net.HttpURLConnection
import java.net.URL

/** The collector answered, but has no such endpoint: its pvsapp predates this app. */
class TooOldException : IOException("pvsapp has no /api/mobile endpoints")

/** pvsapp answered with an error; [message] is its explanation when it gave one. */
class ServerError(val code: Int, message: String) : IOException(message)

/** Plain HTTP GETs to pvsapp's JSON API. Call from a background thread. */
class Client(private val base: String, private val connectMs: Int = 6_000, private val readMs: Int = 12_000) {
    fun get(path: String): String {
        val c = URL(base + path).openConnection() as HttpURLConnection
        c.connectTimeout = connectMs
        c.readTimeout = readMs
        c.setRequestProperty("Accept", "application/json")
        try {
            return when (val code = c.responseCode) {
                200 -> c.inputStream.bufferedReader().use { it.readText() }
                404 -> throw TooOldException()
                else -> {
                    val msg = runCatching { org.json.JSONObject(c.errorStream.bufferedReader().use { it.readText() }).getString("error") }.getOrNull()
                    throw ServerError(code, msg ?: "HTTP $code")
                }
            }
        } finally {
            c.disconnect()
        }
    }
}

/**
 * Turns what the user typed ("192.168.1.20", "pi.local:8080", "http://host:8080/") into
 * "http://host:port". pvsapp's default port 8080 is used when none is given.
 * Returns null if it isn't an address at all.
 */
fun normalizeAddress(input: String): String? {
    var s = input.trim().trimEnd('/')
    if (s.isEmpty() || s.contains(' ')) return null
    if (!s.startsWith("http://") && !s.startsWith("https://")) s = "http://$s"
    val u = runCatching { URL(s) }.getOrNull() ?: return null
    if (u.host.isNullOrEmpty()) return null
    val port = if (u.port != -1) u.port else if (u.protocol == "http") 8080 else -1
    return "${u.protocol}://${u.host}" + if (port != -1) ":$port" else ""
}
