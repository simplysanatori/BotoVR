// Copyright 2026 AzaharVR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

package org.dolphinemu.dolphinemu.vr

import android.app.Activity
import android.app.PendingIntent
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.pm.PackageInstaller
import android.net.Uri
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.provider.Settings
import android.util.Log
import androidx.core.content.IntentCompat
import androidx.core.content.pm.PackageInfoCompat
import org.dolphinemu.dolphinemu.BuildConfig
import java.io.File

// An update from inside the app, after Azahar VR's UpdateInstaller (CitraVR's flow). Boto VR's
// native side downloaded the release's APK from GitHub and checked it against the release's
// SHA256SUMS (Core/SelfUpdate); this hands it to Android's installer, which asks the player and
// takes only an APK signed with this app's key. Nothing starts without the player choosing Update.
// Main thread, except commit.
object UpdateInstaller {
    private const val TAG = "BotoVR"
    private const val POLL_MS = 500L

    // Downloaded, waiting for "install unknown apps".
    private var ready: File? = null
    private var left = false

    fun install(activity: Activity, apk: File) {
        // A debug build is signed with another key and never offers it (VrUi); this is a second
        // guard.
        if (BuildConfig.DEBUG || !BuildConfig.IS_QUEST || !isNewer(activity, apk)) {
            failed()
            return
        }
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O &&
            !activity.packageManager.canRequestPackageInstalls()
        ) {
            try {
                ready = apk
                left = false
                activity.startActivity(
                    Intent(
                        Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES,
                        Uri.parse("package:" + activity.packageName)
                    )
                )
                poll(activity, apk)
            } catch (e: Exception) {
                Log.w(TAG, "Update: no page to allow installs: " + e.message)
                failed()
            }
            return
        }
        ready = null
        val context = activity.applicationContext
        Thread({ commit(context, apk) }, "BotoVRUpdate").start()
    }

    // This app, and a later version of it. Its signature is Android's to check.
    private fun isNewer(context: Context, apk: File): Boolean {
        return try {
            val pm = context.packageManager
            val next = pm.getPackageArchiveInfo(apk.path, 0) ?: return false
            val now = pm.getPackageInfo(context.packageName, 0)
            now.packageName == next.packageName &&
                PackageInfoCompat.getLongVersionCode(next) >
                PackageInfoCompat.getLongVersionCode(now)
        } catch (e: Exception) {
            Log.w(TAG, "Update: not this app's: " + e.message)
            false
        }
    }

    // Some headsets keep the activity running behind the page (no resume to go by).
    private fun poll(activity: Activity, apk: File) {
        Handler(Looper.getMainLooper()).postDelayed({
            if (ready !== apk || activity.isDestroyed)
                return@postDelayed
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O &&
                activity.packageManager.canRequestPackageInstalls()
            ) {
                ready = null
                install(activity, apk)
            } else {
                poll(activity, apk)
            }
        }, POLL_MS)
    }

    // The activity was paused (by the page where installs are allowed).
    fun onPause() {
        left = true
    }

    // Back from that page: goes on where installs are allowed now.
    fun onResume(activity: Activity) {
        val apk = ready ?: return
        if (!left)
            return
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O &&
            activity.packageManager.canRequestPackageInstalls()
        ) {
            ready = null
            install(activity, apk)
        } else {
            failed()
        }
    }

    // The menu offers it again; the APK is deleted (Core/SelfUpdate).
    fun failed() {
        ready = null
        try {
            VrHome.updateFailed()
        } catch (e: UnsatisfiedLinkError) {
            Log.w(TAG, "Update: " + e.message)
        }
    }

    private fun commit(context: Context, apk: File) {
        try {
            val installer = context.packageManager.packageInstaller
            val params =
                PackageInstaller.SessionParams(PackageInstaller.SessionParams.MODE_FULL_INSTALL)
            params.setAppPackageName(context.packageName)
            val id = installer.createSession(params)
            installer.openSession(id).use { session ->
                apk.inputStream().use { input ->
                    session.openWrite("update.apk", 0, apk.length()).use { output ->
                        input.copyTo(output, 65536)
                        session.fsync(output)
                    }
                }
                val intent = Intent(context, UpdateInstallResult::class.java)
                session.commit(
                    PendingIntent.getBroadcast(
                        context, id, intent,
                        PendingIntent.FLAG_UPDATE_CURRENT or mutable()
                    ).intentSender
                )
            }
            apk.delete()
        } catch (e: Exception) {
            Log.w(TAG, "Update: not installed: " + e.message)
            Handler(Looper.getMainLooper()).post { failed() }
        }
    }

    // The installer adds its answer to the intent (Android 12 and newer want that said).
    private fun mutable(): Int =
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) PendingIntent.FLAG_MUTABLE else 0
}

// The installer's answer. An update that is installed ends this process before it comes.
class UpdateInstallResult : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) {
        val status =
            intent.getIntExtra(PackageInstaller.EXTRA_STATUS, PackageInstaller.STATUS_FAILURE)
        if (status == PackageInstaller.STATUS_PENDING_USER_ACTION) {
            val confirm = IntentCompat.getParcelableExtra(
                intent, Intent.EXTRA_INTENT, Intent::class.java
            )
            if (confirm != null) {
                try {
                    context.startActivity(confirm.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
                    return
                } catch (e: Exception) {
                    Log.w("BotoVR", "Update: no install page: " + e.message)
                }
            }
        } else if (status == PackageInstaller.STATUS_SUCCESS) {
            return
        }
        Log.w(
            "BotoVR",
            "Update: installer status " + status + " " +
                intent.getStringExtra(PackageInstaller.EXTRA_STATUS_MESSAGE)
        )
        UpdateInstaller.failed()
    }
}
