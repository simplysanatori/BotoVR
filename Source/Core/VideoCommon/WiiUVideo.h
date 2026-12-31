// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <optional>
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

// Foveated Rendering as the settings and the eyes have it now, for boto_wiiu_set_foveation. Any thread.
BotoWiiUFoveation GetFoveation();
// The headset's UI, each frame: where on the TV's picture the player looks, from its upper left (0 to
// 1, and beyond next to it). Nothing where that isn't known: then it is all in full detail. The rings are
// parts of an eye's picture; `eye_size` is that one's in widths of the TV's.
void SetGaze(const std::optional<std::array<float, 2>>& point, float eye_size);

// CPU thread, before a game opens. The video backend is up, and it is Vulkan. Both structures stay
// valid until Disconnect().
Connection Connect();
// CPU thread, after the game closed or did not open. The video backend shuts down later.
void Disconnect();
}  // namespace WiiUVideo
