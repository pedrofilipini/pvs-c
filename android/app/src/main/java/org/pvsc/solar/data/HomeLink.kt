package org.pvsc.solar.data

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
    private var tunnel: RemoteTunnel? = null
    private var endpointIndex = 0

    /** True while the app's screens are polling: a widget update then leaves the tunnel running. */
    @Volatile var screensActive = false

    /** GET [path] from pvsapp at home through the tunnel, starting it if needed. Background thread. */
    @Synchronized
    fun throughTunnel(r: RemoteConfig, path: String): String {
        val t = tunnel ?: try {
            RemoteTunnel.start(r, endpointIndex).also { tunnel = it }
        } catch (e: UnsatisfiedLinkError) {
            throw IOException("Remote access doesn't work on this phone (its processor type isn't supported).")
        }
        try {
            return Client(t.base, connectMs = 4_000, readMs = 15_000).get(path)
        } catch (e: ServerError) { throw e } catch (e: TooOldException) { throw e } catch (e: IOException) {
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
            return Client(base, connectMs = 2_500).get(path) to false
        } catch (e: ServerError) { throw e } catch (e: TooOldException) { throw e } catch (e: IOException) {
            // not at home: through the tunnel
        }
        return throughTunnel(remote, path) to true
    }
}
