package org.pvsc.solar.data

import android.content.SharedPreferences
import androidx.core.content.edit
import org.json.JSONArray
import org.json.JSONObject

/** One place with a collector ("Home", "Dad's house"): picked at the top of the app. */
data class Profile(val id: String, val name: String)

/**
 * Several places, one active. The active place's data stays under the plain keys the app, the
 * widgets and the alert check have always used ("address", "remote_json", "summary_json", …), so
 * widgets and alerts simply follow the active place. Switching saves those keys into the place
 * being left ("place_<id>") and loads the other place's into them.
 *
 * An app from before places had one collector: it becomes the place "Home" the first time
 * [list] runs, with nothing moved.
 */
object Profiles {
    private const val LIST = "places_json"
    private const val ACTIVE = "place_id"
    private const val STASH = "place_"

    /** What belongs to one place. */
    private val STRINGS = listOf("address", "remote_json", "summary_json", "history_json", "pairing_problem", "widget_error", "pvs_json", "pvs_widget")
    private val LONGS = listOf("summary_at")
    private val BOOLS = listOf("widget_via_internet", "pvs_chosen")
    private val SETS = listOf("alerts_seen")

    fun list(prefs: SharedPreferences): List<Profile> {
        val text = prefs.getString(LIST, null)
        if (text == null) {
            val home = Profile("1", "Home")
            write(prefs, listOf(home), home.id)
            return listOf(home)
        }
        val a = runCatching { JSONArray(text) }.getOrNull() ?: JSONArray()
        val out = List(a.length()) { a.getJSONObject(it).let { o -> Profile(o.getString("id"), o.getString("name")) } }
        return out.ifEmpty { listOf(Profile("1", "Home")).also { write(prefs, it, "1") } }
    }

    /** The active place's id as saved, without the checks of [active]: to notice a switch. */
    fun activeId(prefs: SharedPreferences): String? = prefs.getString(ACTIVE, null)

    fun active(prefs: SharedPreferences): Profile {
        val all = list(prefs)
        val id = prefs.getString(ACTIVE, null)
        return all.firstOrNull { it.id == id } ?: all.first()
    }

    private fun write(prefs: SharedPreferences, all: List<Profile>, activeId: String) = prefs.edit {
        putString(LIST, JSONArray(all.map { JSONObject().put("id", it.id).put("name", it.name) }).toString())
        putString(ACTIVE, activeId)
    }

    /** The saved data of a place that isn't active, as JSON. */
    private fun stash(prefs: SharedPreferences): String {
        val o = JSONObject()
        STRINGS.forEach { k -> prefs.getString(k, null)?.let { o.put(k, it) } }
        LONGS.forEach { k -> if (prefs.contains(k)) o.put(k, prefs.getLong(k, 0L)) }
        BOOLS.forEach { k -> if (prefs.contains(k)) o.put(k, prefs.getBoolean(k, false)) }
        SETS.forEach { k -> prefs.getStringSet(k, null)?.let { o.put(k, JSONArray(it.toList())) } }
        return o.toString()
    }

    private fun SharedPreferences.Editor.unstash(text: String?) {
        (STRINGS + LONGS + BOOLS + SETS).forEach { remove(it) }
        val o = text?.let { runCatching { JSONObject(it) }.getOrNull() } ?: return
        STRINGS.forEach { k -> if (o.has(k)) putString(k, o.getString(k)) }
        LONGS.forEach { k -> if (o.has(k)) putLong(k, o.getLong(k)) }
        BOOLS.forEach { k -> if (o.has(k)) putBoolean(k, o.getBoolean(k)) }
        SETS.forEach { k -> o.optJSONArray(k)?.let { a -> putStringSet(k, List(a.length()) { a.getString(it) }.toSet()) } }
    }

    /** Makes [id] the active place. */
    fun switchTo(prefs: SharedPreferences, id: String) {
        val all = list(prefs)
        val from = active(prefs)
        if (from.id == id || all.none { it.id == id }) return
        val saved = stash(prefs)
        val incoming = prefs.getString(STASH + id, null)
        prefs.edit {
            putString(STASH + from.id, saved)
            remove(STASH + id)
            unstash(incoming)
            putString(ACTIVE, id)
        }
    }

    /** Adds a place called [name], with nothing set up yet, and makes it the active one. */
    fun add(prefs: SharedPreferences, name: String): Profile {
        val all = list(prefs)
        val id = ((all.mapNotNull { it.id.toIntOrNull() }.maxOrNull() ?: 0) + 1).toString()
        val p = Profile(id, name.trim().ifEmpty { "Place $id" })
        write(prefs, all + p, active(prefs).id)
        prefs.edit { putString(STASH + id, "{}") }
        switchTo(prefs, id)
        return p
    }

    fun rename(prefs: SharedPreferences, id: String, name: String) {
        val n = name.trim().ifEmpty { return }
        write(prefs, list(prefs).map { if (it.id == id) it.copy(name = n) else it }, active(prefs).id)
    }

    /**
     * Forgets the place [id] and everything the phone kept about it (its pairing too). Removing
     * the active place switches to another one; removing the only place leaves an empty "Home".
     */
    fun remove(prefs: SharedPreferences, id: String) {
        val all = list(prefs)
        if (all.none { it.id == id }) return
        if (all.size == 1) {
            prefs.edit { unstash(null) }
            write(prefs, listOf(Profile(id, "Home")), id)
            return
        }
        if (active(prefs).id == id) switchTo(prefs, all.first { it.id != id }.id)
        write(prefs, all.filter { it.id != id }, active(prefs).id)
        prefs.edit { remove(STASH + id) }
    }

    /** A place's collector address (the active one's included), for matching a pvsc://pair link. */
    fun address(prefs: SharedPreferences, id: String): String? =
        if (active(prefs).id == id) prefs.getString("address", null)
        else prefs.getString(STASH + id, null)?.let { runCatching { JSONObject(it).optString("address") }.getOrNull() }?.ifEmpty { null }

    /** A place's pairing, for matching a collector's key. */
    fun remote(prefs: SharedPreferences, id: String): RemoteConfig? =
        if (active(prefs).id == id) loadRemote(prefs)
        else prefs.getString(STASH + id, null)
            ?.let { runCatching { JSONObject(it).optString("remote_json") }.getOrNull() }
            ?.ifEmpty { null }?.let { runCatching { parseRemoteConfig(it) }.getOrNull() }
}
