package org.pvsc.solar

import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.material3.Surface
import androidx.compose.runtime.Composable
import com.github.takahirom.roborazzi.captureRoboImage
import org.pvsc.solar.data.Fixtures
import org.pvsc.solar.data.Found
import org.pvsc.solar.data.parseDay
import org.pvsc.solar.ui.DayScreen
import org.pvsc.solar.ui.ThemeMode
import kotlinx.coroutines.flow.flowOf
import androidx.compose.foundation.Image
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.unit.dp
import org.pvsc.solar.data.History
import org.pvsc.solar.data.parseHistory
import org.pvsc.solar.data.parseSummary
import org.pvsc.solar.ui.HistoryScreen
import org.pvsc.solar.ui.NowScreen
import org.pvsc.solar.ui.PanelsScreen
import org.pvsc.solar.ui.PvscTheme
import org.pvsc.solar.ui.SetupScreen
import org.pvsc.solar.ui.RemoteInfo
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import org.robolectric.annotation.GraphicsMode

/**
 * Draws each screen from the made-up site in Fixtures into
 * docs/screenshots/. Runs as a normal test (nothing written) unless started with
 * gradlew testDebugUnitTest --tests "*ScreenshotTest*" -Droborazzi.test.record=true (README.md).
 */
@RunWith(RobolectricTestRunner::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = [35], qualifiers = "w400dp-h1400dp-xxhdpi")
class ScreenshotTest {
    private val summary by lazy { parseSummary(Fixtures.summaryJson()) }
    private val history by lazy { parseHistory(Fixtures.monthlyJson()) }

    private fun shot(name: String, content: @Composable () -> Unit) =
        captureRoboImage("../docs/screenshots/$name.png") { PvscTheme { Surface { content() } } }

    @Test fun now() = shot("now") { NowScreen(summary, PaddingValues(), onPanels = {}) }
    @Test fun history() = shot("history") { HistoryScreen(history, null, PaddingValues()) }
    @Test fun panels() = shot("panels") { PanelsScreen(summary, PaddingValues()) }
    /** right after pvsapp starts its summary has no panels yet: must not crash (it did in 0.3.0) */
    /** The roof drawn from a layout file: the made-up 16 panels in 4 rows, turned 225 degrees. */
    @org.robolectric.annotation.Config(qualifiers = "w360dp-h780dp-xhdpi")
    @Test fun panelsMap() = captureRoboImage("build/panels-map.png") {
        val spots = (0 until 16).map { i ->
            val u = (i % 4) * 87.0; val v = (i / 4) * 139.0; val a = Math.toRadians(225.0)
            org.pvsc.solar.data.MapSpot(summary.panels[i].serial, 1000 + u * Math.cos(a) - v * Math.sin(a), 600 + u * Math.sin(a) + v * Math.cos(a), 225.0)
        }
        PvscTheme { Surface { PanelsScreen(summary.copy(map = org.pvsc.solar.data.PanelMap(87.0, 139.0, spots)), PaddingValues()) } }
    }
    @Test fun panelsEmpty() = captureRoboImage("build/panels-empty.png") {
        PvscTheme { Surface { PanelsScreen(summary.copy(panels = emptyList()), PaddingValues()) } }
    }
    @Test fun historyEmpty() = captureRoboImage("build/history-empty.png") {
        PvscTheme { Surface { HistoryScreen(History(emptyList(), emptyList(), emptyList()), null, PaddingValues()) } }
    }
    private val day by lazy { parseDay(Fixtures.dayJson()) }

    @Test fun setup() = shot("setup") {
        SetupScreen(null, PaddingValues(), connect = { null }, onDone = null, appVersion = "0.2.0",
            discover = { flowOf(Found("pvsapp on raspberrypi", "http://192.168.1.20:8080")) })
    }
    /** Without pvsapp: the live values from the PVS itself, and History's message */
    @org.robolectric.annotation.Config(qualifiers = "w400dp-h560dp-xxhdpi")
    @Test fun pvsNow() = shot("pvs-now") {
        NowScreen(summary.copy(onlyLive = true, alerts = emptyList(), capacityKw = null, panelsExpected = summary.panelsReporting), PaddingValues(), onPanels = {})
    }
    @org.robolectric.annotation.Config(qualifiers = "w400dp-h800dp-xxhdpi")
    @Test fun pvsPanels() = shot("pvs-panels") {
        val listed = summary.panels.filter { it.reporting }          // the PVS leaves out a silent one
        PanelsScreen(summary.copy(onlyLive = true, panels = listed, panelsExpected = listed.size, panelsReporting = listed.size), PaddingValues())
    }
    @org.robolectric.annotation.Config(qualifiers = "w400dp-h500dp-xxhdpi")
    @Test fun pvsHistory() = shot("pvs-history") { org.pvsc.solar.ui.NoHistoryScreen(PaddingValues(), pvsappHere = false) }
    /** Settings once this phone is paired for use away from home */
    @Test fun settingsRemote() = shot("settings-remote") {
        SetupScreen("http://192.168.1.20:8080", PaddingValues(), connect = { null }, onDone = {}, appVersion = "0.3.0",
            discover = { flowOf() },
            remote = RemoteInfo("pvsapp on raspberrypi", 0L, listOf("203.0.113.7"), viaInternet = true))
    }
    /** The electricity price in Settings, and the card it adds to Now */
    @Test fun price() = shot("price") {
        val m = org.pvsc.solar.data.Money("list", true, "", 0.129, 3.12, 61.4, 402.75, 3871.0, org.pvsc.solar.data.Bill(118.2, 61.4, 56.8, 0.0))
        androidx.compose.foundation.layout.Column(Modifier.padding(16.dp), verticalArrangement = androidx.compose.foundation.layout.Arrangement.spacedBy(12.dp)) {
            org.pvsc.solar.ui.MoneyCard(m)
            org.pvsc.solar.ui.PriceCard(m, paired = true, canChange = true, {}, false, null)
        }
    }
    @Test fun day() = shot("day") { DayScreen("2026-06-14", listOf("2026-06-14"), { day }, { null }, onDay = {}, onBack = {}, onRetry = {}) }

    /** the launcher icon, as a round launcher shows it */
    @Test fun icon() = captureRoboImage("../docs/screenshots/icon.png") {
        Box(Modifier.size(144.dp).clip(CircleShape)) {
            Image(painterResource(R.drawable.ic_launcher_background), null, Modifier.fillMaxSize())
            Image(painterResource(R.drawable.ic_launcher_foreground), null, Modifier.fillMaxSize())
        }
    }

    @Config(qualifiers = "+night")
    @Test fun nowDark() = shot("now-dark") { NowScreen(summary, PaddingValues(), onPanels = {}) }

    /** night mode chosen in the app's Settings, whatever the phone is set to */
    @Test fun dayNight() = captureRoboImage("../docs/screenshots/day-night.png") {
        PvscTheme(ThemeMode.Dark) { Surface { DayScreen("2026-06-14", listOf("2026-06-14"), { day }, { null }, onDay = {}, onBack = {}, onRetry = {}) } }
    }
}
