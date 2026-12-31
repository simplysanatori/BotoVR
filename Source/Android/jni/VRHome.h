// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <functional>
#include <string>
#include <vector>

// The VR menu's Games tab while a game runs (VRHome.cpp). All of it on the emulation thread, which
// is the host thread there.
namespace VRHome
{
// Around the games of one EmulationActivity. `start` stops the running game and starts another; the
// second path is its second disc.
void EnterGame(std::function<void(std::vector<std::string> paths)> start);
void LeaveGame();
// The game that is about to start, as it is in the list.
void SetRunning(const std::string& path);
// The list again, once it runs.
void Publish();
}  // namespace VRHome
