// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <string>

#include <boto/boto_wiiu.h>

// What a Wii U game (Core/WiiU) draws with and shows its pictures through.
namespace WiiUVideo
{
struct Connection
{
  const BotoWiiUVulkan* vulkan = nullptr;
  const BotoWiiUVideo* video = nullptr;
  std::string error;
};

// CPU thread, before a game opens. The video backend is up, and it is Vulkan. Both structures stay
// valid until Disconnect().
Connection Connect();
// CPU thread, after the game closed or did not open. The video backend shuts down later.
void Disconnect();
}  // namespace WiiUVideo
