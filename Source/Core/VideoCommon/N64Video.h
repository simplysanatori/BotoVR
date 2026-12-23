// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <string>

#include <boto/boto_n64.h>

// What an N64 game (Core/N64) draws with and shows its pictures through.
namespace N64Video
{
struct Connection
{
  const BotoN64Vulkan* vulkan = nullptr;
  const BotoN64Video* video = nullptr;
  std::string error;
};

// CPU thread, before a game opens. The video backend is up, and it is Vulkan. Both structures stay
// valid until Disconnect(). Without them the game runs with no picture.
Connection Connect();
// CPU thread, after the game closed or did not open. The video backend shuts down later.
void Disconnect();
}  // namespace N64Video
