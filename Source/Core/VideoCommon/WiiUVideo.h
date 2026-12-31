// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <string>

#include <boto/boto_wiiu.h>

#include "Common/CommonTypes.h"

// What a Wii U game (Core/WiiU) draws with and shows its pictures through.
namespace WiiUVideo
{
struct Connection
{
  const BotoWiiUVulkan* vulkan = nullptr;
  const BotoWiiUVideo* video = nullptr;
  std::string error;
};

// Stereoscopic 3D as the settings have it now, for boto_wiiu_set_3d. Another one has another serial.
struct Stereo
{
  BotoWiiU3D view{};
  u64 serial = 0;
};
// Any thread.
Stereo GetStereo();

// CPU thread, before a game opens. The video backend is up, and it is Vulkan. Both structures stay
// valid until Disconnect().
Connection Connect();
// CPU thread, after the game closed or did not open. The video backend shuts down later.
void Disconnect();
}  // namespace WiiUVideo
