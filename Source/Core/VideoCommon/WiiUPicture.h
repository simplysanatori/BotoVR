// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <memory>

#include <boto/boto_wiiu.h>

#include "Common/CommonTypes.h"
#include "Common/MathUtil.h"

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
  // Pixels, for foveation, or 0 where it is off.
  virtual u32 GetShadingRateTexelSize() const = 0;

  // Video thread. A picture into all layers of Boto's texture of the same size, the left eye's and
  // the right eye's, or the same into both where it only has one. The GPU has it
  // queued once Submit() returned, and then the library may draw into its image again.
  virtual void Copy(const BotoWiiUPicture& picture, AbstractTexture* texture) = 0;
  virtual void Submit() = 0;
};

// Any thread.
bool IsRunning();
// The GPU loop.
void RunOnVideoThread();

// CPU thread, all the time. Without a new picture the menus and messages are still drawn.
void OnTick();

// ---- In the window ----

struct WindowPlaces
{
  MathUtil::Rectangle<int> main;
  MathUtil::Rectangle<int> second;
};
// Both screens in a window, as large as they fit. `layout` and `gap` are Screen Layout and Screen
// Gap, `scale` is Secondary Screen Size: at 1 the second one is half as high as the main one.
WindowPlaces PlaceInWindow(int width, int height, float main_aspect, float second_aspect, int layout,
                           int gap, float scale);
// Both in a picture of their own, for screenshots: laid out as in a wide window, the main one with
// the size it is given, and nothing around them.
struct PicturePlaces : WindowPlaces
{
  int width = 0;
  int height = 0;
};
PicturePlaces PlaceInPicture(int main_width, int main_height, float second_aspect, int layout,
                             int gap, float scale);
// Video thread: where they are shown (empty: not at all).
void SetWindowPlaces(const MathUtil::Rectangle<int>& main, const MathUtil::Rectangle<int>& second);
// Where a gamepad's touchpad points in the window.
struct TouchpadDot
{
  float x = 0, y = 0, radius = 0;
};
std::optional<TouchpadDot> GetTouchpadDot();
// The window's thread. The left button on the GamePad's picture is a touch.
// width, height: the window's. In VR all of it is the GamePad's screen, for the mouse or for a
// touchpad that Steam Input turns into one (as Azahar VR's).
void OnMouseMove(float x, float y, int width, int height);
void OnMouseButtons(u32 buttons);
}  // namespace WiiUVideo
