// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <memory>

#include <boto/boto_wiiu.h>

class AbstractTexture;

// A Wii U game's pictures, from the library's thread to the presenter (WiiUVideo.cpp).
//
// As with an N64 game (N64Picture.h) the video thread is in the GPU loop with an empty FIFO: a new
// picture wakes it, and it presents from there. There are two screens, the TV and the GamePad.
namespace WiiUVideo
{
// Boto's graphics device, for the library. The Vulkan backend makes it
// (AbstractGfx::CreateWiiUDevice).
class Device
{
public:
  virtual ~Device() = default;

  // Null when the GPU lacks something it needs.
  virtual const BotoWiiUVulkan* GetVulkan() const = 0;

  // Video thread. A picture into all layers of Boto's texture of the same size. The GPU has it
  // queued once Submit() returned, and then the library may draw into its image again.
  virtual void Copy(const BotoWiiUPicture& picture, AbstractTexture* texture) = 0;
  virtual void Submit() = 0;
};

// Any thread.
bool IsRunning();
// The GPU loop.
void RunOnVideoThread();
// Video thread: the GamePad's picture, or null before the first one.
std::shared_ptr<AbstractTexture> GetGamePadPicture();
}  // namespace WiiUVideo
