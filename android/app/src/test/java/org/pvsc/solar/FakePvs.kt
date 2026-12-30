package org.pvsc.solar

import java.net.InetAddress
import java.net.ServerSocket
import java.net.Socket
import java.util.Base64
import java.util.concurrent.CopyOnWriteArrayList
import kotlin.concurrent.thread

/** A stand-in PVS with made-up values, over plain HTTP: serial without a login, the rest with one. */
class FakePvs(val serial: String = "ZT000000000000A1B2C") : AutoCloseable {
    private val server = ServerSocket(0, 50, InetAddress.getByName("127.0.0.1"))
    val base = "http://127.0.0.1:${server.localPort}"
    val asked = CopyOnWriteArrayList<String>()
    @Volatile var session = "one"
    @Volatile var solarKw = "3.250000"
    @Volatile var homeMeter = true

    init {
        thread(isDaemon = true) { runCatching { while (true) { val c = server.accept(); thread(isDaemon = true) { runCatching { c.use(::answer) } } } } }
    }

    private fun vars(vararg v: Pair<String, String>) =
        v.joinToString(",", "{\"values\":[", "],\"count\":${v.size}}") { "{\"name\":\"${it.first}\",\"value\":\"${it.second}\"}" }

    private fun answer(c: Socket) {
        val lines = c.getInputStream().bufferedReader()
        val path = lines.readLine().split(" ")[1]
        val head = generateSequence { lines.readLine().takeIf { it.isNotEmpty() } }.associate { it.substringBefore(": ").lowercase() to it.substringAfter(": ") }
        asked += path
        val good = "basic " + Base64.getEncoder().encodeToString("ssm_owner:${serial.takeLast(5)}".toByteArray())
        var extra = ""
        val body = when {
            path == "/vars?name=/sys/info/serialnum" -> vars("/sys/info/serialnum" to serial)
            path == "/auth?login" -> if (head["authorization"] == good) "{}".also { extra = "Set-Cookie: session=$session; HttpOnly\r\n" } else null
            head["cookie"] != "session=$session" -> null
            path.startsWith("/vars?match=/sys/livedata") -> vars(
                "/sys/livedata/time" to "1781440000", "/sys/livedata/pv_p" to solarKw, "/sys/livedata/pv_en" to "12345.600000",
                "/sys/livedata/net_p" to "-2.150000", "/sys/livedata/site_load_p" to "1.100000", "/sys/livedata/soc" to "nan",
            )
            path.startsWith("/vars?match=/sys/devices/meter") -> vars(
                "/sys/devices/meter/0/prodMdlNm" to "PVS6M0400p", "/sys/devices/meter/0/netLtea3phsumKwh" to "12345.6",
                "/sys/devices/meter/1/prodMdlNm" to "PVS6M0400c", "/sys/devices/meter/1/netLtea3phsumKwh" to if (homeMeter) "-900.5" else "0.000000",
            )
            path.startsWith("/vars?match=/sys/devices/inverter") -> vars(
                *(0 until 3).flatMap { i ->
                    val at = "/sys/devices/inverter/$i"
                    listOf(
                        "$at/sn" to "E0000000000000${i + 1}", "$at/p3phsumKw" to "0.2${5 - i}0000", "$at/ltea3phsumKwh" to "410$i.500000",
                        "$at/msmtEps" to java.time.Instant.now().minusSeconds(if (i == 2) 7200 else 240).truncatedTo(java.time.temporal.ChronoUnit.SECONDS).toString(),
                    )
                }.toTypedArray(),
            )
            else -> null
        }
        val b = (body ?: "{}").toByteArray()
        c.getOutputStream().write("HTTP/1.1 ${if (body == null) "400 Bad Request" else "200 OK"}\r\n${extra}Content-Length: ${b.size}\r\nConnection: close\r\n\r\n".toByteArray() + b)
    }

    override fun close() = server.close()
}
