package org.pvsc.solar.widget

import android.app.Activity
import android.view.View
import android.view.ViewGroup
import android.widget.FrameLayout
import androidx.compose.ui.unit.DpSize
import androidx.compose.ui.unit.dp
import androidx.glance.appwidget.ExperimentalGlanceRemoteViewsApi
import androidx.glance.appwidget.GlanceRemoteViews
import android.graphics.Bitmap
import android.graphics.Canvas
import java.io.File
import kotlinx.coroutines.runBlocking
import org.junit.Test
import org.junit.runner.RunWith
import org.pvsc.solar.data.Fixtures
import org.pvsc.solar.data.Live
import org.pvsc.solar.data.parseSummary
import org.pvsc.solar.ui.ThemeMode
import org.robolectric.Robolectric
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import org.robolectric.annotation.GraphicsMode
import java.util.TimeZone

/**
 * Draws both home-screen widgets from the made-up site in Fixtures, day and night:
 *  - the widget picker's previews, res/drawable-nodpi/ and res/drawable-night-nodpi/
 *  - the pictures in README.md, docs/screenshots/widgets*.png
 * Like ScreenshotTest, nothing is written unless started with -Droborazzi.test.record=true (README.md).
 */
@OptIn(ExperimentalGlanceRemoteViewsApi::class)
@RunWith(RobolectricTestRunner::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = [35], qualifiers = "w400dp-h800dp-xxhdpi")
class WidgetPreviewTest {
    /** A 2x1 and a 3x2 widget on a typical 360 dp-wide phone. */
    private val small = DpSize(170.dp, 80.dp)
    private val curve = DpSize(250.dp, 180.dp)

    private fun data(theme: ThemeMode): WidgetData {
        TimeZone.setDefault(TimeZone.getTimeZone("UTC"))   // the made-up site's clock: 1:30 PM
        val s = parseSummary(Fixtures.summaryJson())
        return WidgetData(connected = true, summary = s, at = s.now * 1000, error = null, refreshing = false, theme = theme)
    }

    /** Glance content → RemoteViews → a real view of [size], as a launcher would show it. */
    private fun render(size: DpSize, content: @androidx.compose.runtime.Composable () -> Unit): View {
        val activity = Robolectric.buildActivity(Activity::class.java).setup().get()
        val rv = runBlocking { GlanceRemoteViews().compose(activity, size, content = content).remoteViews }
        val d = activity.resources.displayMetrics.density
        val frame = FrameLayout(activity)
        frame.addView(rv.apply(activity, frame), ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT))
        val w = (size.width.value * d).toInt()
        val h = (size.height.value * d).toInt()
        frame.measure(View.MeasureSpec.makeMeasureSpec(w, View.MeasureSpec.EXACTLY), View.MeasureSpec.makeMeasureSpec(h, View.MeasureSpec.EXACTLY))
        frame.layout(0, 0, w, h)
        return frame
    }

    private fun both(theme: ThemeMode, nightRes: Boolean) {
        val res = if (nightRes) "src/main/res/drawable-night-nodpi" else "src/main/res/drawable-nodpi"
        val doc = if (theme == ThemeMode.Dark) "-night" else ""
        save(render(small) { SmallContent(data(theme)) }, "$res/widget_small_preview.png", "../docs/screenshots/widget-small$doc.png")
        save(render(curve) { CurveContent(data(theme)) }, "$res/widget_curve_preview.png", "../docs/screenshots/widget-curve$doc.png")
    }

    /** Drawn on a transparent image, so the rounded corners stay see-through. */
    private fun save(view: View, vararg paths: String) {
        val bmp = Bitmap.createBitmap(view.width, view.height, Bitmap.Config.ARGB_8888)
        view.draw(Canvas(bmp))
        check(bmp.getPixel(bmp.width / 2, bmp.height / 2) != 0) { "nothing drawn" }
        if (System.getProperty("roborazzi.test.record") != "true") return
        for (p in paths) File(p).apply { parentFile?.mkdirs() }.outputStream().use { bmp.compress(Bitmap.CompressFormat.PNG, 100, it) }
    }

    @Test fun day() = both(ThemeMode.Light, nightRes = false)
    @Test fun night() = both(ThemeMode.Dark, nightRes = true)

    /** After sunset ("daylight": false): home use now and the last 24 hours, docs/screenshots/widget-*-nosun*.png */
    private fun noSun(theme: ThemeMode) {
        val d = data(theme)
        val s = d.summary!!.copy(
            daylight = false, now = d.summary!!.todayStart + 21 * 3600 + 40 * 60, alerts = emptyList(),
            live = Live(solarKw = 0.0, homeKw = 0.62, gridKw = 0.62, batteryKw = null, batterySoc = null),
        )
        val n = WidgetData(connected = true, summary = s, at = s.now * 1000, error = null, refreshing = false, theme = theme)
        val doc = if (theme == ThemeMode.Dark) "-night" else ""
        save(render(small) { SmallContent(n) }, "../docs/screenshots/widget-small-nosun$doc.png")
        save(render(curve) { CurveContent(n) }, "../docs/screenshots/widget-curve-nosun$doc.png")
    }

    /** The 3x2 widget as narrow as on a 320 dp-wide phone (Mi A3), with 24.1 kWh today: the
     *  number must stay clear of the attention dot. Written to build/, not to the README. */
    @Test fun curveNarrow() {
        val v = render(DpSize(190.dp, 178.dp)) { CurveContent(data(ThemeMode.Dark)) }
        save(v, "build/widget-curve-narrow.png")
    }

    /** A place that reads its PVS without pvsapp: solar and home use now, docs/screenshots/widget-*-pvs*.png */
    private fun pvs(theme: ThemeMode) {
        val s = data(theme).summary!!.copy(onlyLive = true, alerts = emptyList())
        val d = WidgetData(connected = true, summary = s, at = s.now * 1000, error = null, refreshing = false, theme = theme, pvsOnly = true)
        val doc = if (theme == ThemeMode.Dark) "-night" else ""
        save(render(small) { SmallContent(d) }, "../docs/screenshots/widget-small-pvs$doc.png")
        save(render(curve) { CurveContent(d) }, "../docs/screenshots/widget-curve-pvs$doc.png")
        save(render(DpSize(190.dp, 178.dp)) { CurveContent(d) }, "build/widget-curve-pvs-narrow$doc.png")
    }

    @Test fun pvsDay() = pvs(ThemeMode.Light)
    @Test fun pvsNight() = pvs(ThemeMode.Dark)

    @Test fun noSunDay() = noSun(ThemeMode.Light)
    @Test fun noSunNight() = noSun(ThemeMode.Dark)
}
