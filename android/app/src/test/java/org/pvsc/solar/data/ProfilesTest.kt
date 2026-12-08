package org.pvsc.solar.data

import android.content.Context
import androidx.core.content.edit
import org.robolectric.RuntimeEnvironment
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Before
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner

/** Places: each keeps its own collector, pairing and saved data under the app's usual keys. */
@RunWith(RobolectricTestRunner::class)
class ProfilesTest {
    private val prefs = RuntimeEnvironment.getApplication().getSharedPreferences("profiles-test", Context.MODE_PRIVATE)

    @Before fun clear() = prefs.edit { clear() }

    @Test fun olderAppBecomesHome() {
        prefs.edit { putString("address", "http://192.168.1.20:8080"); putString("summary_json", "{}") }
        assertEquals(listOf(Profile("1", "Home")), Profiles.list(prefs))
        assertEquals("http://192.168.1.20:8080", prefs.getString("address", null))
        assertEquals("http://192.168.1.20:8080", Profiles.address(prefs, "1"))
    }

    @Test fun switchingKeepsEachPlacesData() {
        prefs.edit {
            putString("address", "http://192.168.1.20:8080"); putLong("summary_at", 5L)
            putStringSet("alerts_seen", setOf("pvs_offline")); putString("theme", "Dark")
        }
        val dad = Profiles.add(prefs, " Dad's house ")
        assertEquals("Dad's house", dad.name)
        assertEquals(dad, Profiles.active(prefs))
        assertNull(prefs.getString("address", null))           // new place: nothing set up
        assertFalse(prefs.contains("summary_at"))
        assertEquals("Dark", prefs.getString("theme", null))   // the app's own settings stay
        assertEquals("http://192.168.1.20:8080", Profiles.address(prefs, "1"))

        prefs.edit { putString("address", "http://192.168.1.50:8080") }
        Profiles.switchTo(prefs, "1")
        assertEquals("http://192.168.1.20:8080", prefs.getString("address", null))
        assertEquals(5L, prefs.getLong("summary_at", 0L))
        assertEquals(setOf("pvs_offline"), prefs.getStringSet("alerts_seen", null))
        assertEquals("http://192.168.1.50:8080", Profiles.address(prefs, dad.id))

        Profiles.switchTo(prefs, dad.id)
        assertEquals("http://192.168.1.50:8080", prefs.getString("address", null))
        assertNull(prefs.getStringSet("alerts_seen", null))
    }

    @Test fun renameAndRemove() {
        prefs.edit { putString("address", "http://192.168.1.20:8080") }
        val dad = Profiles.add(prefs, "Dad")
        Profiles.rename(prefs, dad.id, "Dad's house")
        Profiles.rename(prefs, dad.id, "  ")                   // a blank name is ignored
        assertEquals("Dad's house", Profiles.active(prefs).name)

        Profiles.remove(prefs, dad.id)                         // the active one: back to Home
        assertEquals(listOf(Profile("1", "Home")), Profiles.list(prefs))
        assertEquals("http://192.168.1.20:8080", prefs.getString("address", null))

        Profiles.remove(prefs, "1")                            // the only one: an empty Home
        assertEquals(1, Profiles.list(prefs).size)
        assertNull(prefs.getString("address", null))
    }

    @Test fun pairingOfAnotherPlace() {
        val r = RemoteConfig("priv", "a2V5", "10.77.0.2", 51820, listOf("203.0.113.7"), null, 0L)
        saveRemote(prefs, r)
        Profiles.add(prefs, "Dad's house")
        assertNull(loadRemote(prefs))
        assertEquals(r, Profiles.remote(prefs, "1"))
    }
}
