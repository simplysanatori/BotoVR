// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// SPDX-License-Identifier: GPL-3.0-or-later

// The VR home's panel: Boto VR's own Qt window, shown in VR while no game runs, as Azahar VR does
// (frame_xr.h, HomePanelImage and HomePanelEvent). The window's side (DolphinQt/VRMirror) renders
// the window into an image; the VR side (VideoCommon/VR/VRHome, FrameUI) shows it on a panel, casts
// the controller rays at it and sends back what they did, which the window's side gives Qt as the
// mouse and keyboard.

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace Common::VR
{
// An image of the Qt window: RGBA8, sRGB values, opaque, rows top down.
struct HomePanelImage
{
  uint32_t width = 0;
  uint32_t height = 0;
  std::vector<uint8_t> rgba;
  // How much wider the panel is than the width it was placed with (1 = as placed): a window shown
  // larger, or a dialog that does not fit it, gets a larger panel (>= 1).
  float panel_scale = 1.0f;
};

// What the controllers did on the panel. u, v: 0..1 across the image (v down).
struct HomePanelEvent
{
  enum class Type : uint8_t
  {
    Move,
    Leave,
    Press,
    Release,
    Wheel,
    Escape,
  };
  enum class Button : uint8_t
  {
    Left,
    Right,
  };
  Type type = Type::Move;
  Button button = Button::Left;
  float u = 0.0f;
  float v = 0.0f;
  float wheel = 0.0f;  // Wheel: notches, positive scrolls up
};

namespace HomePanel
{
// Set by the window's side: the panel replaces the VR home's game list while set, and `handler`
// gets the panel's input on the VR thread (queue it to the GUI thread). Empty: no panel. Any thread.
void SetHandler(std::function<void(const HomePanelEvent&)> handler);
bool HasHandler();
// Called by the VR side. Does nothing without a handler.
void Send(const HomePanelEvent& event);

// The newest image of the window (any thread). Shown from the next frame on.
void SetImage(std::shared_ptr<const HomePanelImage> image);
std::shared_ptr<const HomePanelImage> GetImage();

// Set by the VR side while the home's session shows the panel (any thread): the window's side
// renders the window only then.
void SetShown(bool shown);
bool IsShown();
}  // namespace HomePanel
}  // namespace Common::VR
