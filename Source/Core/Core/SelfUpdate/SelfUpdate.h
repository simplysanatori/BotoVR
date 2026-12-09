// Copyright 2026 AzaharVR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// Boto VR's update check and update, after Azahar VR's (update_checker, desktop_update,
// quest_update): once a day, and only with Check for Updates on, one HTTPS GET of the latest release
// of simplysanatori/BotoVR. Nothing else is sent. When the player chooses Update, the release's
// file for this platform and SHA256SUMS are downloaded from GitHub, the SHA-256 is checked, and:
//   Frame:     unpacked under ~/.cache/botovr/Update; when Boto VR closes a detached helper waits
//              for it to be gone and runs the release's own install.sh (Steam library left alone).
//   AppImage:  written beside it; when Boto VR closes it takes the AppImage's place.
//   Quest:     handed to Android's installer (VrHomeActivity takes it, UpdateInstaller.kt).
//   Others (Windows, the Linux tarball, a Frame copy outside ~/botovr): the release page opens.
// The network and the files are on a thread of its own; nothing here runs on the XR pacing thread.

#pragma once

#include <functional>
#include <string>
#include <string_view>

#include "Common/CommonTypes.h"
#include "Core/SelfUpdate/Release.h"

namespace SelfUpdate
{
// How this copy is updated.
enum class Method
{
  Install,   // downloaded and installed by Boto VR
  OpenPage,  // the release page opens
  Manual,    // the XR Elite: Android's installer page has no working controls there (Azahar VR)
};

// What the menus show.
struct View
{
  Phase phase = Phase::Idle;
  std::string version;  // of the newer release, "0.1.1"
  int percent = 0;
  Method method = Method::OpenPage;
  // Only at the VR home: an update on Android ends the app, and with it a running game.
  bool home_only = false;
  Failure failure = Failure::None;
  u32 failures = 0;

  bool Shown() const;  // a newer version is known
  bool operator==(const View&) const = default;
};

// This build checks for updates: a release build (BOTOVR_RELEASE_BUILD), or a test build with
// BOTOVR_UPDATE_TEST_URL set.
bool IsAvailable();
// How this copy is updated (looked at once).
Method GetMethod();

// Host thread, once the program is up: checks when Check for Updates is on and a day has passed
// since the last check, else uses that one's answer. `done` runs on the worker thread when the
// answer is known (also when there is none).
void Check(std::function<void()> done = {});

// Host thread: the Update action. Available: starts the download (Install), or says what to do.
// While downloading: cancels it.
enum class Pressed
{
  Nothing,
  Started,
  Cancelled,
  OpenPage,  // open ReleasePage()
  Manual,    // say how the XR Elite installs it
};
Pressed Press();

// Any thread.
View GetView();
std::string GetReleasePage();
// This build's version, "0.1.0".
std::string_view GetCurrentVersion();

// Android, host thread: the verified APK, once, for Android's installer; "" none. The update is
// then Installing.
std::string TakeApk();
// Android's installer did not install it.
void InstallFailed();

// Host thread, as the program closes: stops a download, and a Ready update starts its helper (Frame)
// or takes the AppImage's place.
void Shutdown();
}  // namespace SelfUpdate
