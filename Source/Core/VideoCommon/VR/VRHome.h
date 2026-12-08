// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#if defined(ENABLE_VR) && defined(ANDROID)

#include <functional>
#include <string>

// The VR home of a standalone headset: with no game, an OpenXR session of its own shows the VR
// menu on its Games tab (VrUi::SetHome). A game is started by the app once the home has stopped
// (GamesHost::play); the game's session is the video backend's, as always.
namespace VR::Home
{
// A thread of its own runs the session; another calls `host_tick` (about 60 times a second),
// which is to run the host jobs (Core::HostDispatchJobs) as the app's host thread. The OpenXR
// loader must have the activity (OpenXRManager::SetAndroidAppInfo). False: it runs already.
bool Start(std::function<void()> host_tick);
// Waits for the session to end.
void Stop();
bool IsRunning();
// Why it ended, or empty.
std::string GetFailure();
}  // namespace VR::Home

#endif
