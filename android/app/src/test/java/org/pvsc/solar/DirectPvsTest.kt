package org.pvsc.solar

import android.content.Context
import androidx.compose.ui.test.junit4.createEmptyComposeRule
import androidx.compose.ui.test.onAllNodesWithText
import androidx.compose.ui.test.onNodeWithContentDescription
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollTo
import androidx.test.core.app.ActivityScenario
import androidx.test.core.app.ApplicationProvider
import com.github.takahirom.roborazzi.ExperimentalRoborazziApi
import com.github.takahirom.roborazzi.captureScreenRoboImage
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.pvsc.solar.data.PvsConfig
import org.pvsc.solar.data.savePvs
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import org.robolectric.annotation.GraphicsMode

/** The whole app reading a stand-in PVS itself, without pvsapp. */
@OptIn(ExperimentalRoborazziApi::class)
@RunWith(RobolectricTestRunner::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = [35], qualifiers = "w400dp-h860dp-xhdpi")
class DirectPvsTest {
    @get:Rule val rule = createEmptyComposeRule()
    private val pvs = FakePvs()
    private var app: ActivityScenario<MainActivity>? = null
    private val prefs by lazy { ApplicationProvider.getApplicationContext<Context>().getSharedPreferences("pvsc", Context.MODE_PRIVATE) }

    private fun start(address: String? = null, chosen: Boolean = false, paired: Boolean = false) {
        savePvs(prefs, PvsConfig(pvs.base, pvs.serial))
        prefs.edit().putString("address", address).putBoolean("pvs_chosen", chosen).commit()
        if (address != null) prefs.edit().putString("summary_json", org.pvsc.solar.data.Fixtures.summaryJson()).putLong("summary_at", 1).commit()
        forgetLastApp()
        app = ActivityScenario.launch(MainActivity::class.java)
    }

    @After fun stop() { app?.close(); pvs.close() }

    private fun waitFor(text: String) = rule.waitUntil(20_000) { rule.onAllNodesWithText(text, substring = true).fetchSemanticsNodes().isNotEmpty() }

    @Test fun liveValuesOnlyAndNothingSaved() {
        start()
        waitFor("Live from your PVS")
        rule.onNodeWithText("3.25", substring = true).assertExists()
        rule.onNodeWithText("Solar produced since install").assertExists()
        captureScreenRoboImage("build/pvs-now.png")
        rule.onAllNodesWithText("Panels")[0].performClick()
        waitFor("Power at the last report")
        rule.onNodeWithText("2 of 3").assertExists()
        rule.onNodeWithText("250 W").assertExists()
        rule.onNodeWithText("230 W").assertDoesNotExist()
        captureScreenRoboImage("build/pvs-panels.png")
        rule.onNodeWithText("History").performClick()
        waitFor("No history without pvsapp")
        rule.onNodeWithText("Get pvsapp on GitHub").assertExists()
        captureScreenRoboImage("build/pvs-history.png")
        assertFalse(prefs.all.keys.any { it.startsWith("summary") || it.startsWith("history") })
        rule.onNodeWithContentDescription("Settings").performClick()
        waitFor("In use now")
        rule.onNodeWithText("In use now", substring = true).performScrollTo()
        captureScreenRoboImage("build/pvs-settings.png")
    }

    /** pvsapp doesn't answer (nothing listens there): the PVS fills in, and pvsapp's data stays saved. */
    @Test fun standsInForPvsapp() {
        start(address = "http://127.0.0.1:9")
        waitFor("pvsapp doesn't answer: live from your PVS")
        assertEquals(1L, prefs.getLong("summary_at", 0))
    }

    @Test fun chosenThenBackToPvsapp() {
        start(address = "http://127.0.0.1:9", chosen = true)
        waitFor("Live from your PVS")
        rule.onNodeWithText("History").performClick()
        waitFor("choose Use pvsapp again")
        rule.onNodeWithContentDescription("Settings").performClick()
        waitFor("Use pvsapp again")
        rule.onNodeWithText("Use pvsapp again").performScrollTo().performClick()
        assertTrue(!prefs.getBoolean("pvs_chosen", true))
    }
}
