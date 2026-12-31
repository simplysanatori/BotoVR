// SPDX-License-Identifier: GPL-2.0-or-later

package org.dolphinemu.dolphinemu.vr

import android.app.Activity

// The VR home: the VR menu on its Games tab with no game (Source/Android/jni/VRHome.cpp).
object VrHome {
    // The activity must be resumed. False: it runs already, or a game does.
    @JvmStatic
    external fun start(activity: Activity): Boolean

    // Waits for the session to end.
    @JvmStatic
    external fun stop()

    @JvmStatic
    external fun isRunning(): Boolean

    // Why it ended, or empty.
    @JvmStatic
    external fun getFailure(): String

    // The game chosen in the menu and its second disc, once.
    @JvmStatic
    external fun takeGame(): Array<String>?

    // The checked APK of an update, once, for Android's installer (UpdateInstaller).
    @JvmStatic
    external fun takeUpdate(): String?

    // Android did not install it.
    @JvmStatic
    external fun updateFailed()
}
