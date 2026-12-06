package org.pvsc.solar.ui

import androidx.compose.foundation.isSystemInDarkTheme
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.darkColorScheme
import androidx.compose.material3.lightColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.ReadOnlyComposable
import androidx.compose.ui.graphics.Color

/** Colours with a meaning, used the same way on every screen. */
object Pal {
    val solar = Color(0xFFF59E0B)        // amber: produced by the panels
    val home = Color(0xFF3B82F6)         // blue: used by the home
    val export = Color(0xFF10B981)       // green: sent to the grid
    val import = Color(0xFF8B5CF6)       // violet: bought from the grid
    val good = Color(0xFF16A34A)
    val warning = Color(0xFFD97706)
    val critical = Color(0xFFDC2626)
}

private val Light = lightColorScheme(
    primary = Color(0xFFB45309),
    onPrimary = Color.White,
    primaryContainer = Color(0xFFFFEDD5),
    onPrimaryContainer = Color(0xFF431407),
    secondary = Color(0xFF1D4ED8),
    secondaryContainer = Color(0xFFFFE4C2),
    onSecondaryContainer = Color(0xFF431407),
    background = Color(0xFFFFFBF5),
    surface = Color(0xFFFFFBF5),
    surfaceContainer = Color(0xFFF7F1E8),
    surfaceContainerHigh = Color(0xFFF1EADF),
    surfaceContainerLow = Color(0xFFFBF6EE),
)

private val Dark = darkColorScheme(
    primary = Color(0xFFFBBF24),
    onPrimary = Color(0xFF3B2300),
    primaryContainer = Color(0xFF4A3000),
    onPrimaryContainer = Color(0xFFFFE8B0),
    secondary = Color(0xFF93C5FD),
    secondaryContainer = Color(0xFF4A3000),
    onSecondaryContainer = Color(0xFFFFE8B0),
    background = Color(0xFF14161A),
    surface = Color(0xFF14161A),
    surfaceContainer = Color(0xFF1E2127),
    surfaceContainerHigh = Color(0xFF262A31),
    surfaceContainerLow = Color(0xFF1A1D22),
)

@Composable
fun PvscTheme(mode: ThemeMode = ThemeMode.System, content: @Composable () -> Unit) {
    val dark = when (mode) {
        ThemeMode.System -> isSystemInDarkTheme()
        ThemeMode.Light -> false
        ThemeMode.Dark -> true
    }
    MaterialTheme(colorScheme = if (dark) Dark else Light, content = content)
}

/** Day or night colours: Auto follows the phone's dark mode; the choice is saved (Settings). */
enum class ThemeMode(val label: String) { System("Auto"), Light("Day"), Dark("Night") }

/** Soft background for an alert or status card of the given level. */
@Composable
@ReadOnlyComposable
fun levelColor(level: String): Color = when (level) {
    "critical" -> Pal.critical
    "warning" -> Pal.warning
    else -> MaterialTheme.colorScheme.secondary
}
