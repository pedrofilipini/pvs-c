package org.pvsc.solar

import android.content.Context
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.test.SemanticsNodeInteraction
import androidx.compose.ui.test.junit4.createEmptyComposeRule
import androidx.compose.ui.test.onAllNodesWithText
import androidx.compose.ui.test.onNodeWithContentDescription
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.onRoot
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performTouchInput
import androidx.compose.ui.test.swipeLeft
import androidx.compose.ui.test.swipeRight
import androidx.test.core.app.ActivityScenario
import androidx.test.core.app.ApplicationProvider
import com.github.takahirom.roborazzi.ExperimentalRoborazziApi
import com.github.takahirom.roborazzi.captureRoboImage
import com.github.takahirom.roborazzi.captureScreenRoboImage
import org.junit.After
import org.junit.Before
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.pvsc.solar.data.Fixtures
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import org.robolectric.annotation.GraphicsMode
import java.net.InetAddress
import java.net.ServerSocket
import java.net.Socket
import kotlin.concurrent.thread

/** The whole app against a stand-in pvsapp with the made-up site: moving around in History. */
@OptIn(ExperimentalRoborazziApi::class)
@RunWith(RobolectricTestRunner::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = [35], qualifiers = "w400dp-h1500dp-xhdpi")
class InteractionTest {
    /** One stand-in pvsapp for all the tests. */
    private companion object {
        val server = ServerSocket(0, 50, InetAddress.getByName("127.0.0.1")).also { s ->
            thread(isDaemon = true) {
                while (true) {
                    val c = s.accept()
                    thread(isDaemon = true) { runCatching { c.use(::answer) } }
                }
            }
        }

        private fun answer(c: Socket) {
            val lines = c.getInputStream().bufferedReader()
            val path = lines.readLine().split(" ")[1]
            while (lines.readLine().isNotEmpty()) { /* headers */ }
            val body = when (path.substringBefore("?")) {
                "/api/mobile/summary" -> Fixtures.summaryJson()
                "/api/energy/monthly" -> Fixtures.monthlyJson()
                "/api/mobile/day" -> Fixtures.dayJson().replace("2026-06-14", path.substringAfter("date="))
                else -> null
            }
            val b = (body ?: "{}").toByteArray()
            val status = if (body == null) "404 Not Found" else "200 OK"
            c.getOutputStream().write("HTTP/1.1 $status\r\nContent-Type: application/json\r\nContent-Length: ${b.size}\r\nConnection: close\r\n\r\n".toByteArray() + b)
        }
    }

    @get:Rule val rule = createEmptyComposeRule()
    private lateinit var app: ActivityScenario<MainActivity>

    @Before fun start() {
        val ctx = ApplicationProvider.getApplicationContext<Context>()
        ctx.getSharedPreferences("pvsc", Context.MODE_PRIVATE).edit().putString("address", "http://127.0.0.1:${server.localPort}").commit()
        forgetLastApp()
        app = ActivityScenario.launch(MainActivity::class.java)
        waitFor("History")
        rule.onNodeWithText("History").performClick()
        waitFor("Days")
    }

    @After fun stop() { app.close() }

    private fun waitFor(text: String) = rule.waitUntil(20_000) { rule.onAllNodesWithText(text, substring = true).fetchSemanticsNodes().isNotEmpty() }
    private fun shown(text: String): SemanticsNodeInteraction = rule.onNodeWithText(text, substring = true).assertExists()

    private fun tap(text: String) = rule.onAllNodesWithText(text, substring = true)[0].performClick()

    /** 8 to 12 June, picked in the calendar. */
    private fun pickAWeek() {
        tap("17 May – ")
        waitFor("Days to show")
        tap("June 8, 2026")
        shown("Now tap the last day")
        captureScreenRoboImage("build/pick-days.png")
        tap("June 12, 2026")
        rule.onNodeWithText("Show").performClick()
        rule.onAllNodesWithText("8 Jun – 12 Jun 2026")[0].assertExists()
    }

    private fun title(day: String) = rule.waitUntil(20_000) { rule.onAllNodesWithText(day).fetchSemanticsNodes().size == 1 && rule.onAllNodesWithText("Through the day").fetchSemanticsNodes().isNotEmpty() }

    @Test fun chosenDaysStayAfterOpeningADay() {
        pickAWeek()
        tap("Wed 10 Jun")
        title("Wed 10 Jun 2026")
        rule.onNodeWithContentDescription("Back").performClick()
        rule.onAllNodesWithText("8 Jun – 12 Jun 2026")[0].assertExists()
        rule.onNodeWithText("Now").performClick()
        rule.onNodeWithText("History").performClick()
        rule.onAllNodesWithText("8 Jun – 12 Jun 2026")[0].assertExists()
    }

    @Test fun slidesBetweenDaysWithData() {
        tap("Fri 5 Jun")
        title("Fri 5 Jun 2026")
        rule.onRoot().performTouchInput { swipeLeft() }
        title("Sat 6 Jun 2026")
        rule.onRoot().performTouchInput { swipeRight() }
        title("Fri 5 Jun 2026")
        rule.onRoot().performTouchInput { swipeRight() }   // 1 to 4 June have no data
        title("Sun 31 May 2026")
    }

    @Test fun picksARangeOfMonths() {
        rule.onNodeWithText("Months").performClick()
        tap("Jul 2024 – Jun 2026")
        rule.onNodeWithContentDescription("Previous year").performClick()
        rule.onNodeWithText("Mar").performClick()
        shown("Now tap the last month")
        rule.onNodeWithText("Aug").performClick()
        captureScreenRoboImage("build/pick-months.png")
        rule.onNodeWithText("Show").performClick()
        rule.onAllNodesWithText("Mar 2025 – Aug 2025")[0].assertExists()
        rule.onNodeWithContentDescription("Earlier").performClick()
        rule.onAllNodesWithText("Sep 2024 – Feb 2025")[0].assertExists()
    }

    /** Holding the curve shows its values and sliding then moves them: the page stays on the day. */
    @Test fun holdingTheCurveReadsIt() {
        tap("Sat 13 Jun")
        title("Sat 13 Jun 2026")
        val y = rule.onNodeWithText("Through the day").fetchSemanticsNode().boundsInRoot.bottom + 300f
        rule.onRoot().performTouchInput { down(Offset(500f, y)); advanceEventTime(300); move() }
        rule.waitForIdle()
        rule.onRoot().captureRoboImage("build/read-1.png")
        rule.onRoot().performTouchInput { moveTo(Offset(400f, y)); moveTo(Offset(250f, y)) }
        rule.waitForIdle()
        rule.onRoot().captureRoboImage("build/read-2.png")
        rule.onRoot().performTouchInput { up() }
        title("Sat 13 Jun 2026")
    }
}
