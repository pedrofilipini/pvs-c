package org.pvsc.solar.data

import android.util.Log
import java.io.IOException

/**
 * The WireGuard tunnel to home, one per app process, shared by the app's screens and the
 * home-screen widgets. Two tunnels with the same key at once would keep replacing each
 * other's session at home, so everything goes through this one.
 *
 * The tunnel runs while the screens poll ([screensActive]); a widget update started while the
 * app is closed opens it for one request and closes it again (see widget/RefreshWorker.kt).
 */
object HomeLink {
    private const val TAG = "SolarTunnel"
    private var tunnel: RemoteTunnel? = null
    /** The pairing [tunnel] was started with: another place's pairing needs another tunnel. */
    private var tunnelKey: String? = null
    private var endpointIndex = 0

    /** Set by the app and the widget update: lets the tunnel see the phone's network ([netState]). */
    @Volatile var appContext: android.content.Context? = null

    /** True while the app's screens are polling: a widget update then leaves the tunnel running. */
    @Volatile var screensActive = false

    /** GET [path] from pvsapp at home through the tunnel, starting it if needed. Background thread. */
    @Synchronized
    fun throughTunnel(r: RemoteConfig, path: String): String {
        val key = r.privateKey + r.serverPublicKey
        if (tunnel != null && tunnelKey != key) { stopTunnel(); endpointIndex = 0 }
        tunnelKey = key
        val t = tunnel ?: try {
            appContext?.let { netState(it) }.let { net ->
                RemoteTunnel.start(r, endpointIndex, net).also { tunnel = it; Log.i(TAG, "tunnel started towards ${it.endpoint} (${net ?: "no network"})") }
            }
        } catch (e: UnsatisfiedLinkError) {
            throw IOException("Remote access doesn't work on this phone (its processor type isn't supported).")
        }
        try {
            return Client(t.base, connectMs = 4_000, readMs = 15_000).get(path)
        } catch (e: ServerError) { throw e } catch (e: TooOldException) { throw e } catch (e: IOException) {
            Log.w(TAG, "$path through the tunnel to ${t.endpoint} failed (last handshake ${t.lastHandshake}, ${appContext?.let { netState(it) } ?: "no network"}): $e")
            // try the next of home's addresses next time
            stopTunnel()
            if (r.endpoints.size > 1) endpointIndex = (endpointIndex + 1) % r.endpoints.size
            throw e
        }
    }

    @Synchronized
    fun stopTunnel() {
        val t = tunnel ?: return
        tunnel = null
        runCatching { t.stop() }
    }

    /**
     * One GET for a widget update: the home address first (short timeout), then the tunnel when
     * remote access is set up. Returns the answer and whether it came over the internet.
     * Background thread.
     */
    fun getOnce(base: String, remote: RemoteConfig?, path: String): Pair<String, Boolean> {
        if (remote == null) return Client(base).get(path) to false
        try {
            if (!isOwnCollector(base, remote)) throw IOException("another collector answers at $base")
            return Client(base, connectMs = 2_500).get(path) to false
        } catch (e: ServerError) { throw e } catch (e: TooOldException) { throw e } catch (e: IOException) {
            // not at that place: through the tunnel
        }
        return throughTunnel(remote, path) to true
    }

    /**
     * Whether the pvsapp answering at [base] is the one [r] is paired with (see [isOtherCollector]).
     * Throws when nothing answers. A pvsapp that can't say counts as the right one.
     */
    fun isOwnCollector(base: String, r: RemoteConfig): Boolean {
        val text = try {
            Client(base, connectMs = 2_500).get(endpointsPath(r))
        } catch (e: ServerError) { return true } catch (e: TooOldException) { return true }
        val info = runCatching { parseEndpointsInfo(text) }.getOrNull() ?: return true
        return !isOtherCollector(r, info)
    }
}
