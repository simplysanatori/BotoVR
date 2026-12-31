// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <string>

#include <boto/boto_wiiu.h>

// libboto-wiiu, which runs Wii U games. It is a file of its own beside Boto, and Boto runs without
// it.
namespace WiiU
{
struct Library
{
  decltype(&boto_wiiu_info) info = nullptr;
  decltype(&boto_wiiu_packs) packs = nullptr;
  decltype(&boto_wiiu_set_pack) set_pack = nullptr;
  decltype(&boto_wiiu_open) open = nullptr;
  decltype(&boto_wiiu_pause) pause = nullptr;
  decltype(&boto_wiiu_speed) speed = nullptr;
  decltype(&boto_wiiu_set_3d) set_3d = nullptr;
  decltype(&boto_wiiu_set_foveation) set_foveation = nullptr;
  decltype(&boto_wiiu_running) running = nullptr;
  decltype(&boto_wiiu_error) error = nullptr;
  decltype(&boto_wiiu_close) close = nullptr;
};

// The one beside the program or in its lib folder. It stays loaded once it was. Any thread.
const Library* GetLibrary(std::string* error);

// Why no Wii U game can start now, for the player, or empty. Host thread.
std::string GetBootError();
}  // namespace WiiU
