// Copyright 2026 Boto VR contributors
// SPDX-License-Identifier: GPL-2.0-or-later

// The player's own RomM server in the headset's menu: signing in, its GameCube, Wii, N64 and Wii U games, and
// downloading one of them into the games folder. The network is on two threads of its own.

#pragma once

#include <string>
#include <string_view>

#include "OnlineLibrary/RomM.h"

namespace UICommon::RomM
{
// Sets the menu's RomMHost. Reads the saved server and token.
void Init();
// Stops what is on its way. A download goes on next time.
void Shutdown();

// What Dolphin opens as one file.
bool IsPlayableFile(std::string_view file_name);
// Plain http is only for this machine.
bool IsLoopback(std::string_view address);
// "romm.example" of an address with more around it.
std::string GetHostName(std::string_view address);
}  // namespace UICommon::RomM
