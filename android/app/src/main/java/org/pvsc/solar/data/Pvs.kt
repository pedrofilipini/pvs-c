package org.pvsc.solar.data

import android.content.Context
import android.content.SharedPreferences
import android.net.ConnectivityManager
import android.net.NetworkCapabilities
import android.util.Base64
import androidx.core.content.edit
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.async
import kotlinx.coroutines.awaitAll
import kotlinx.coroutines.coroutineScope
import org.json.JSONException
import org.json.JSONObject
import java.io.IOException
import java.net.HttpURLConnection
import java.net.Inet4Address
import java.net.InetSocketAddress
import java.net.Socket
import java.net.URL
import java.security.SecureRandom
import java.security.cert.X509Certificate
import javax.net.ssl.HostnameVerifier
import javax.net.ssl.HttpsURLConnection
import javax.net.ssl.SSLContext
import javax.net.ssl.X509TrustManager

/*
 * Reading the PVS itself, for people without pvsapp: the live values only, only on the home
 * network, while the app is open and for a home-screen widget's update. Nothing that is read is
 * kept on the phone, except the last reading a widget shows ([saveForWidget]).
 * docs/PROTOCOL.md describes the PVS's local web interface used here.
 */

/** A PVS chosen on this phone. [serial] tells it from another home's PVS at the same address. */
data class PvsConfig(val host: String, val serial: String)

fun loadPvs(prefs: SharedPreferences): PvsConfig? =
    prefs.getString("pvs_json", null)?.let { t -> runCatching { JSONObject(t).let { PvsConfig(it.getString("host"), it.getString("serial")) } }.getOrNull() }

fun savePvs(prefs: SharedPreferences, p: PvsConfig) =
    prefs.edit { putString("pvs_json", JSONObject().put("host", p.host).put("serial", p.serial).toString()) }

enum class Source { Pvsapp, Pvs }

/**
 * Where to read from, first choice first. pvsapp comes before the PVS, because it has the
 * history. The PVS stands in for a pvsapp that doesn't answer, except on a phone paired for away
 * from home: that one never touches the PVS unless the user chose it ([pvsChosen]), and a chosen
 * PVS is the only source.
 */
fun sourceOrder(address: String?, paired: Boolean, pvs: PvsConfig?, pvsChosen: Boolean): List<Source> = when {
    pvs != null && pvsChosen -> listOf(Source.Pvs)
    address != null && (paired || pvs == null) -> listOf(Source.Pvsapp)
    address != null -> listOf(Source.Pvsapp, Source.Pvs)
    pvs != null -> listOf(Source.Pvs)
    else -> emptyList()
}

/** The PVS, when it is what the active place reads (as the app and the widgets do); else null. */
fun pvsOnly(prefs: SharedPreferences): PvsConfig? = loadPvs(prefs)?.takeIf { p ->
    sourceOrder(prefs.getString("address", null), loadRemote(prefs) != null, p, prefs.getBoolean("pvs_chosen", false)).firstOrNull() == Source.Pvs
}

/** Keeps solar and home use now for the widgets, in place of the reading before. */
fun saveForWidget(prefs: SharedPreferences, s: Summary, atMs: Long) = prefs.edit {
    val o = JSONObject().put("at", atMs).put("home_meter", s.sources.showHome)
    s.live?.solarKw?.let { o.put("solar", it) }
    s.live?.homeKw?.let { o.put("home", it) }
    putString("pvs_widget", o.toString())
    remove("widget_error")
}

/** What [saveForWidget] kept, and when it was read (ms). */
fun loadForWidget(prefs: SharedPreferences): Pair<Summary, Long>? = prefs.getString("pvs_widget", null)?.let { t ->
    runCatching {
        val o = JSONObject(t)
        fun v(k: String) = if (o.has(k)) o.getDouble(k) else null
        val home = o.getBoolean("home_meter")
        val s = pvsSummary(emptyMap(), PvsDevices(production = true, consumption = home, panelsKw = null, panelsKwh = null), o.getLong("at") / 1000)
        s.copy(live = Live(v("solar"), v("home"), null, null, null)) to o.getLong("at")
    }.getOrNull()
}

/** "https://192.168.1.50/", "192.168.1.50" -> "192.168.1.50"; null when it isn't an address. */
fun pvsHost(input: String): String? =
    input.trim().removePrefix("https://").removePrefix("http://").substringBefore('/')
        .takeIf { Regex("[A-Za-z0-9.-]{1,253}").matches(it) }

/** Another PVS answers at the address: the phone is at another place. */
class OtherPvsException : IOException("a different PVS answers at this address")

/** The PVS answered, but not with what the app needs. */
class PvsAnswerException(message: String) : IOException(message)

/** The PVS's {"values": [{"name", "value"}, ...]} as a map. */
fun parseVars(text: String): Map<String, String> {
    val a = JSONObject(text).getJSONArray("values")
    return (0 until a.length()).associate { i -> a.getJSONObject(i).let { it.getString("name") to it.optString("value") } }
}

private fun Map<String, String>.num(k: String): Double? = this[k]?.trim()?.toDoubleOrNull()?.takeIf { it.isFinite() }

/** What the slowly changing part of the PVS says: which meters measure, the panels and their sums. */
data class PvsDevices(val production: Boolean, val consumption: Boolean, val panelsKw: Double?, val panelsKwh: Double?, val panels: List<Panel> = emptyList())

/** Fields of each device: /sys/devices/meter/0/sn -> {"0": {"sn": ...}}. */
private fun devices(v: Map<String, String>, kind: String): Collection<Map<String, String>> {
    val at = "/sys/devices/$kind/"
    return v.entries.filter { it.key.startsWith(at) }.groupBy { it.key.removePrefix(at).substringBefore('/') }
        .values.map { l -> l.associate { it.key.substringAfterLast('/') to it.value } }
}

/** The same rules as pvsapp's src/pvsapp_sources.inc: a meter without current clamps reads 0 forever. */
fun pvsDevices(meters: Map<String, String>, inverters: Map<String, String>, nowS: Long): PvsDevices {
    fun measures(m: Map<String, String>) =
        listOf("ltea3phsumKwh", "netLtea3phsumKwh", "posLtea3phsumKwh", "negLtea3phsumKwh", "i1A", "i2A").any { k -> Math.abs(m.num(k) ?: 0.0) >= 0.05 } ||
            Math.abs(m.num("p3phsumKw") ?: 0.0) >= 0.002
    fun kind(m: Map<String, String>) =
        listOf(m["sn"], m["prodMdlNm"]).firstNotNullOfOrNull { s -> s?.trim()?.lastOrNull()?.lowercaseChar()?.takeIf { it == 'p' || it == 'c' } }
    val (home, solar) = devices(meters, "meter").partition { kind(it) == 'c' }
    val panels = devices(inverters, "inverter")
        .mapNotNull { p ->
            val t = p["msmtEps"]?.let { runCatching { java.time.Instant.parse(it).epochSecond }.getOrNull() }
            // panels stop reporting at night: an older report says nothing about now
            p["sn"]?.let { Panel(it, null, t != null && nowS - t <= 1800, p.num("p3phsumKw"), null, t, p.num("ltea3phsumKwh")) }
        }
    return PvsDevices(
        production = solar.any(::measures), consumption = home.any(::measures),
        panelsKw = if (panels.isEmpty()) null else panels.filter { it.reporting }.sumOf { (it.kw ?: 0.0).coerceAtLeast(0.0) },
        panelsKwh = panels.mapNotNull { it.lifetimeKwh }.takeIf { it.isNotEmpty() }?.sum(),
        panels = panels,
    )
}

/** The live values as a [Summary] with nothing but "now" and the panels in it ([Summary.onlyLive]). */
fun pvsSummary(live: Map<String, String>, d: PvsDevices, nowS: Long): Summary {
    fun v(k: String) = live.num("/sys/livedata/$k")
    val fromPanels = !d.production && d.panelsKw != null
    val solar = if (fromPanels) d.panelsKw else v("pv_p")
    val grid = v("net_p").takeIf { d.consumption }
    val home = when {
        !d.consumption -> null
        fromPanels -> if (solar != null && grid != null) (solar + grid).coerceAtLeast(0.0) else null   // the PVS's own leaves the solar out
        else -> v("site_load_p")
    }
    return Summary(
        api = SUPPORTED_API, now = nowS, utcOffsetS = 0, state = "ok", liveAt = v("time")?.toLong(), lastError = null,
        live = Live(solar, home, grid, v("ess_p"), v("soc")),
        capacityKw = null, lifetimeSolarKwh = if (fromPanels) d.panelsKwh else v("pv_en"),
        today = null, yesterday = null, thisMonth = null, thisYear = null,
        todayStart = 0, yesterdayStart = 0, curveToday = emptyList(), curveYesterday = emptyList(),
        panelsExpected = d.panels.size, panelsReporting = d.panels.count { it.reporting }, layout = "", panels = d.panels, alerts = emptyList(),
        sources = Sources(productionMeter = d.production, consumptionMeter = d.consumption, panels = d.panels.isNotEmpty(), solarFromPanels = fromPanels),
        onlyLive = true,
    )
}

/**
 * The PVS at [host]. Its certificate is self-signed, so it can't be checked; the login
 * ("ssm_owner" and the end of the serial number, which it tells anyone on the network) is no
 * secret either. Only this client accepts such a certificate. Call from a background thread.
 */
class PvsClient(host: String, private val connectMs: Int = 4_000, private val readMs: Int = 10_000) {
    private val base = if ("://" in host) host else "https://$host"      // with a scheme: only in tests
    private var cookie: String? = null
    private var devices: PvsDevices? = null
    private var devicesAt = 0L

    private fun open(path: String): HttpURLConnection = (URL(base + path).openConnection() as HttpURLConnection).apply {
        connectTimeout = connectMs
        readTimeout = readMs
        useCaches = false
        if (this is HttpsURLConnection) { sslSocketFactory = anyCertificate; hostnameVerifier = anyName }
    }

    /** The answer's code and text, read to its end so the connection is used again. */
    private fun get(path: String, vararg headers: Pair<String, String>): Pair<Int, String> {
        val c = open(path)
        headers.forEach { (k, v) -> c.setRequestProperty(k, v) }
        val code = c.responseCode
        val text = (if (code < 400) c.inputStream else c.errorStream)?.bufferedReader()?.use { it.readText() } ?: ""
        if (path == LOGIN && code == 200) cookie = c.getHeaderField("Set-Cookie")?.substringBefore(';')
        return code to text
    }

    /** The serial number: a PVS tells it without a login, so this also shows whether it is one. */
    fun serial(): String {
        val (code, text) = get("/vars?name=/sys/info/serialnum")
        val s = if (code == 200) runCatching { parseVars(text)["/sys/info/serialnum"] }.getOrNull()?.trim() else null
        return s?.takeIf { it.length >= 5 } ?: throw PvsAnswerException("this isn't a PVS")
    }

    private fun login(serial: String) {
        val auth = Base64.encodeToString("ssm_owner:${serial.takeLast(5)}".toByteArray(), Base64.NO_WRAP)
        cookie = null
        val (code, _) = get(LOGIN, "Authorization" to "basic $auth")
        if (code != 200 || cookie == null) throw PvsAnswerException("the PVS refused the login")
    }

    private fun vars(match: String, serial: String): Map<String, String> {
        for (again in listOf(false, true)) {
            if (cookie == null || again) login(serial)          // no session yet, or it expired
            val (code, text) = get("/vars?match=$match", "Cookie" to cookie!!)
            if (code == 200) return try { parseVars(text) } catch (e: JSONException) { throw PvsAnswerException("unexpected answer") }
        }
        throw PvsAnswerException("the PVS doesn't give its live values")
    }

    /** The values now. The first time it makes sure this is the PVS with [serial]. */
    @Synchronized
    fun read(serial: String): Summary {
        val now = System.currentTimeMillis() / 1000
        if (cookie == null && serial() != serial) throw OtherPvsException()
        val d = devices.takeIf { now - devicesAt < 60 } ?: pvsDevices(          // panels report every 5 to 10 minutes
            vars("/sys/devices/meter/", serial), vars("/sys/devices/inverter/", serial), now,
        ).also { devices = it; devicesAt = now }
        val live = vars("/sys/livedata", serial)
        if (live.isEmpty()) throw PvsAnswerException("the PVS doesn't give its live values")
        return pvsSummary(live, d, now)
    }

    private companion object {
        const val LOGIN = "/auth?login"
        // one object for all requests: Android reuses a connection only for the same one, and a new
        // encrypted connection for every reading would be needless work for the PVS
        val anyName = HostnameVerifier { _, _ -> true }
        val anyCertificate by lazy {
            @Suppress("CustomX509TrustManager", "TrustAllX509TrustManager")
            val all = object : X509TrustManager {
                override fun checkClientTrusted(chain: Array<X509Certificate>, authType: String) {}
                override fun checkServerTrusted(chain: Array<X509Certificate>, authType: String) {}
                override fun getAcceptedIssuers(): Array<X509Certificate> = emptyArray()
            }
            SSLContext.getInstance("TLS").apply { init(null, arrayOf(all), SecureRandom()) }.socketFactory
        }
    }
}

/**
 * Looks for a PVS on the Wi-Fi the phone is on, as pvsapp does (src/pvs_find.c): the addresses
 * next to the phone's that answer on port 443 are asked for a PVS serial number. Only when the
 * user asks for it; takes a few seconds.
 */
suspend fun findPvs(ctx: Context): List<PvsConfig> = coroutineScope {
    val cm = ctx.getSystemService(ConnectivityManager::class.java) ?: return@coroutineScope emptyList()
    val n = cm.activeNetwork
    val caps = cm.getNetworkCapabilities(n)
    if (caps == null || caps.hasTransport(NetworkCapabilities.TRANSPORT_CELLULAR)) return@coroutineScope emptyList()
    val mine = cm.getLinkProperties(n)?.linkAddresses.orEmpty().map { it.address }.filterIsInstance<Inet4Address>()
        .filter { it.isSiteLocalAddress }.map { it.hostAddress!! }
    mine.map { it.substringBeforeLast('.') }.distinct().flatMap { net -> (1..254).map { "$net.$it" } }.filter { it !in mine }.map { ip ->
        async(Dispatchers.IO) {
            val open = runCatching { Socket().use { it.connect(InetSocketAddress(ip, 443), 900) } }.isSuccess
            if (!open) null else runCatching { PvsConfig(ip, PvsClient(ip, 2_000, 4_000).serial()) }.getOrNull()
        }
    }.awaitAll().filterNotNull()
}
