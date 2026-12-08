package org.pvsc.solar

import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.Surface
import androidx.compose.ui.Modifier
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.unit.dp
import com.github.takahirom.roborazzi.captureScreenRoboImage
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.pvsc.solar.data.Profile
import org.pvsc.solar.ui.PlacePicker
import org.pvsc.solar.ui.PvscTheme
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import org.robolectric.annotation.GraphicsMode

/**
 * The place menu at the top of the app, open. A menu is a window of its own, so this captures
 * the whole screen instead of one composable (see ScreenshotTest for how to record).
 */
@RunWith(RobolectricTestRunner::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = [35], qualifiers = "w260dp-h420dp-xxhdpi")
class PlacesScreenshotTest {
    @get:Rule val compose = createComposeRule()

    @Test fun places() {
        compose.setContent {
            PvscTheme {
                Surface(Modifier.fillMaxSize()) {
                    Box(Modifier.padding(start = 16.dp, top = 16.dp)) {
                        PlacePicker(
                            Profile("1", "Home"), listOf(Profile("1", "Home"), Profile("2", "Dad's house")), pairedHere = true,
                            onSwitch = {}, onAdd = {}, onRename = {}, onRemove = {}, startOpen = true,
                        )
                    }
                }
            }
        }
        compose.waitForIdle()
        captureScreenRoboImage("../docs/screenshots/places.png")
    }
}
