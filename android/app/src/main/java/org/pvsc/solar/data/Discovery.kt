package org.pvsc.solar.data

import android.content.Context
import android.net.nsd.NsdManager
import android.net.nsd.NsdServiceInfo
import android.os.Build
import kotlinx.coroutines.channels.awaitClose
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.callbackFlow
import java.io.IOException
import java.net.Inet4Address
import java.net.InetAddress

/** A pvsapp found on the network: its name ("pvsapp on raspberrypi") and address ("http://192.168.1.20:8080"). */
data class Found(val name: String, val address: String)

/** The service type pvsapp announces (src/pvsapp_mdns.c). */
private const val SERVICE = "_pvsapp._tcp"

/**
 * Finds pvsapp on the home network with Android's own service discovery (mDNS / DNS-SD, the
 * way phones find printers and TVs). No permission is needed and nothing leaves the network.
 * Emits each collector once its address is known; runs until the flow is cancelled.
 */
fun discoverCollectors(context: Context): Flow<Found> = callbackFlow {
    val nsd = context.getSystemService(NsdManager::class.java) ?: run { close(IOException("no service discovery")); return@callbackFlow }
    // older Android resolves one service at a time: queue them
    val pending = ArrayDeque<NsdServiceInfo>()
    var resolving = false
    val lock = Any()

    fun next() {
        val info = synchronized(lock) {
            if (resolving) return
            pending.removeFirstOrNull()?.also { resolving = true }
        } ?: return
        @Suppress("DEPRECATION")
        nsd.resolveService(info, object : NsdManager.ResolveListener {
            override fun onResolveFailed(si: NsdServiceInfo, errorCode: Int) {
                synchronized(lock) { resolving = false }
                next()
            }

            override fun onServiceResolved(si: NsdServiceInfo) {
                addressOf(si)?.let { trySend(Found(si.serviceName, it)) }
                synchronized(lock) { resolving = false }
                next()
            }
        })
    }

    val listener = object : NsdManager.DiscoveryListener {
        override fun onStartDiscoveryFailed(serviceType: String, errorCode: Int) { close(IOException("discovery failed ($errorCode)")) }
        override fun onStopDiscoveryFailed(serviceType: String, errorCode: Int) {}
        override fun onDiscoveryStarted(serviceType: String) {}
        override fun onDiscoveryStopped(serviceType: String) {}
        override fun onServiceLost(si: NsdServiceInfo) {}
        override fun onServiceFound(si: NsdServiceInfo) {
            synchronized(lock) { pending.addLast(si) }
            next()
        }
    }
    nsd.discoverServices(SERVICE, NsdManager.PROTOCOL_DNS_SD, listener)
    awaitClose { runCatching { nsd.stopServiceDiscovery(listener) } }
}

/** "http://192.168.1.20:8080": an IPv4 address when there is one */
private fun addressOf(si: NsdServiceInfo): String? {
    val all: List<InetAddress> = if (Build.VERSION.SDK_INT >= 34) si.hostAddresses else @Suppress("DEPRECATION") listOfNotNull(si.host)
    val a = all.firstOrNull { it is Inet4Address } ?: all.firstOrNull() ?: return null
    if (si.port <= 0) return null
    val host = a.hostAddress?.substringBefore('%') ?: return null
    return "http://" + (if (a is Inet4Address) host else "[$host]") + ":" + si.port
}
