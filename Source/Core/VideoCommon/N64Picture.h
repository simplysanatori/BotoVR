// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <boto/boto_n64.h>

class AbstractTexture;

// An N64 game's pictures, from RT64's threads to the presenter (N64Video.cpp).
//
// The VI does not run for these games, so nothing presents an XFB. The video thread is still in the
// GPU loop, with an empty FIFO: a new picture, or a refresh of the headset, wakes it, and it
// presents from there (RunOnVideoThread).
namespace N64Video
{
// Boto's graphics device, for RT64. The Vulkan backend makes it (AbstractGfx::CreateN64Device).
class Device
{
public:
  virtual ~Device() = default;

  // Null when the GPU lacks something RT64 needs.
  virtual const BotoN64Vulkan* GetVulkan() const = 0;

  // Video thread. RT64's images into Boto's textures of the same sizes: each eye into its layer of
  // `texture` (the flat picture into all of them), and the HUD, if there is a new one, into `hud`.
  // The GPU has it queued on return, so RT64 may draw into them again.
  virtual void Copy(const BotoN64Picture& picture, AbstractTexture* texture,
                    AbstractTexture* hud) = 0;
};

// Any thread.
bool IsRunning();
// The headset's pacing thread: the eyes are drawn for every refresh (Immersive).
bool WantsEveryRefresh();
void OnRefresh();
// The GPU loop.
void RunOnVideoThread();

// CPU thread, with each frame. Without a new picture the menus and messages are still drawn.
void OnFrame();
// The shape the picture is shown in, for a widescreen code. 0: the console's own.
void SetAspect(float aspect);
}  // namespace N64Video
