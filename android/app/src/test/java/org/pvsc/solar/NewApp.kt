package org.pvsc.solar

import androidx.lifecycle.ViewModelProvider

/**
 * Each test has its own Application, but androidx keeps the first one for every view model, whose
 * saved settings would then be the first test's. Forget it before starting the app.
 */
fun forgetLastApp() {
    ViewModelProvider.AndroidViewModelFactory::class.java.getDeclaredField("_instance").apply { isAccessible = true }.set(null, null)
}
