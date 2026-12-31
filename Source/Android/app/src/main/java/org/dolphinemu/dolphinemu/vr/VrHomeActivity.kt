// SPDX-License-Identifier: GPL-2.0-or-later

package org.dolphinemu.dolphinemu.vr

import android.content.Intent
import android.content.pm.PackageManager
import android.graphics.Color
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.os.Environment
import android.os.Handler
import android.os.Looper
import org.dolphinemu.dolphinemu.features.settings.model.Settings
import android.view.View
import android.widget.Toast
import androidx.appcompat.app.AppCompatActivity
import androidx.preference.PreferenceManager
import org.dolphinemu.dolphinemu.activities.EmulationActivity
import org.dolphinemu.dolphinemu.features.settings.model.QuestVrSettings
import org.dolphinemu.dolphinemu.model.GameFileCache
import org.dolphinemu.dolphinemu.utils.AfterDirectoryInitializationRunner
import org.dolphinemu.dolphinemu.utils.DirectoryInitialization
import java.io.File

// What a standalone headset opens: the VR menu's Games tab, in VR, with no game. A game chosen
// there is started as any game is (EmulationActivity), and the home comes back when it stops.
class VrHomeActivity : AppCompatActivity() {
    private val handler = Handler(Looper.getMainLooper())
    private var ready = false
    private var resumed = false
    private var running = false
    private var restarted = false

    private val poll = object : Runnable {
        override fun run() {
            val game = VrHome.takeGame()
            if (game != null) {
                stopHome()
                EmulationActivity.launch(this@VrHomeActivity, game, false)
                return
            }
            // Update in the menu, downloaded and checked: Android's installer asks the player.
            val update = VrHome.takeUpdate()
            if (update != null)
                UpdateInstaller.install(this@VrHomeActivity, File(update))
            if (!VrHome.isRunning()) {
                // It failed, or the runtime stopped the session while this is still in front (the
                // headset taken off and put on again): once more, then the app closes.
                val failure = VrHome.getFailure()
                stopHome()
                if (failure.isEmpty() && resumed && !restarted) {
                    restarted = true
                    handler.postDelayed({ startHome() }, RESTART_MS)
                    return
                }
                if (failure.isNotEmpty())
                    Toast.makeText(this@VrHomeActivity, failure, Toast.LENGTH_LONG).show()
                finish()
                return
            }
            handler.postDelayed(this, POLL_MS)
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        window.decorView.systemUiVisibility =
            View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY or
                View.SYSTEM_UI_FLAG_FULLSCREEN or
                View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
        setContentView(View(this).apply { setBackgroundColor(Color.BLACK) })

        if (DirectoryInitialization.shouldStart(this))
            DirectoryInitialization.start(this)
        AfterDirectoryInitializationRunner().runWithLifecycle(this) {
            ready = true
            addGamesFolder()
            // The controllers as the Frame has them, with nothing asked (there is no 2D list here).
            if (QuestVrSettings.shouldAskAboutControllerSetup()) {
                Settings().use { settings ->
                    settings.loadSettings()
                    QuestVrSettings.recordControllerSetupChoice(settings, true)
                    settings.saveSettings()
                }
            }
            if (!askForStorage() && !askForEyeTracking())
                startHome()
        }
    }

    override fun onResume() {
        super.onResume()
        resumed = true
        restarted = false
        UpdateInstaller.onResume(this)
        if (ready && askForEyeTracking())
            return
        startHome()
    }

    override fun onRequestPermissionsResult(
        requestCode: Int,
        permissions: Array<String>,
        grantResults: IntArray
    ) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults)
        startHome()
    }

    override fun onPause() {
        resumed = false
        UpdateInstaller.onPause()
        handler.removeCallbacksAndMessages(null)
        stopHome()
        super.onPause()
    }

    private fun startHome() {
        if (!ready || !resumed || running)
            return
        EmulationActivity.stopIgnoringLaunchRequests()
        if (!VrHome.start(this)) {
            finish()
            return
        }
        running = true
        handler.post(poll)
    }

    private fun stopHome() {
        handler.removeCallbacks(poll)
        if (running) {
            running = false
            VrHome.stop()
        }
    }

    // With no folder of games yet: the app's own Games folder, which a computer can reach over USB
    // (Android/data/<package>/files/Games), also where All Files Access is not given.
    private fun addGamesFolder() {
        if (GameFileCache.getIsoPaths().isNotEmpty())
            return
        val folder = File(getExternalFilesDir(null), "Games")
        if (folder.isDirectory || folder.mkdirs())
            GameFileCache.setIsoPaths(arrayOf(folder.absolutePath))
    }

    // The menu's folder browser reads the headset's storage. Asked once, on Meta's headsets only:
    // HTC's settings have no page for it.
    private fun askForStorage(): Boolean {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.R || Environment.isExternalStorageManager())
            return false
        val manufacturer = Build.MANUFACTURER.lowercase()
        if (manufacturer != "oculus" && manufacturer != "meta")
            return false
        val preferences = PreferenceManager.getDefaultSharedPreferences(this)
        if (preferences.getBoolean(KEY_ASKED_STORAGE, false))
            return false
        preferences.edit().putBoolean(KEY_ASKED_STORAGE, true).apply()
        return try {
            startActivity(
                Intent(android.provider.Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION)
                    .setData(Uri.parse("package:$packageName"))
            )
            true
        } catch (e: Exception) {
            false
        }
    }

    // Asked once, on Meta's headsets that have eye tracking.
    private fun askForEyeTracking(): Boolean {
        if (!packageManager.hasSystemFeature(EYE_TRACKING_FEATURE) ||
            checkSelfPermission(EYE_TRACKING) == PackageManager.PERMISSION_GRANTED
        ) {
            return false
        }
        val preferences = PreferenceManager.getDefaultSharedPreferences(this)
        if (preferences.getBoolean(KEY_ASKED_EYE_TRACKING, false))
            return false
        preferences.edit().putBoolean(KEY_ASKED_EYE_TRACKING, true).apply()
        requestPermissions(arrayOf(EYE_TRACKING), 0)
        return true
    }

    companion object {
        private const val EYE_TRACKING_FEATURE = "oculus.software.eye_tracking"
        private const val EYE_TRACKING = "com.oculus.permission.EYE_TRACKING"
        private const val KEY_ASKED_EYE_TRACKING = "vr_home_asked_eye_tracking"
        private const val POLL_MS = 100L
        private const val RESTART_MS = 1000L
        private const val KEY_ASKED_STORAGE = "vr_home_asked_storage"
    }
}
