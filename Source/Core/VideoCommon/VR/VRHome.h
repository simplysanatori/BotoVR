// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#if defined(ENABLE_VR) && defined(__linux__)

#include <functional>
#include <string>

// The VR home: with no game, an OpenXR session of its own shows the VR menu on its Games tab
// (VrUi::SetHome), or Boto VR's own window where the window's side has set a panel
// (Common/VR/HomePanel.h), as Azahar VR does on the Steam Frame. A game is started once the home
// has stopped; the game's session is the video backend's, as always. On Linux the home uses the
// Vulkan device the video backend keeps between VR games (SteamVR's compositor still uses its
// memory after a session), and leaves it there.
namespace VR::Home
{
// A thread of its own runs the session; another calls `host_tick` (about 60 times a second),
// which is to run the host jobs (Core::HostDispatchJobs) as the app's host thread, or to queue them
// to it. On Android the OpenXR loader must have the activity (OpenXRManager::SetAndroidAppInfo).
// False: it runs already.
bool Start(std::function<void()> host_tick);
// Waits for the session to end.
void Stop();
bool IsRunning();
// Why it ended, or empty.
std::string GetFailure();
}  // namespace VR::Home

#endif
