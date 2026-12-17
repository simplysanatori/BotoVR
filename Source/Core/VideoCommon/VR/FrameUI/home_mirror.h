// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// SPDX-License-Identifier: GPL-3.0-or-later

// The VR home's panel of Boto VR's own window (Common/VR/HomePanel.h): what the controllers do on
// it, as the mouse and Escape. From Azahar VR (frame_xr/qt_mirror/mirror_panel.cpp, Pointer). The
// panel is placed and moved as the VR menu (VrUi); this only points. No OpenXR calls: it is tested
// on its own.
//
//   Trigger of the pointing hand, or A   left click (hold to drag)
//   Right Stick Click, short             right click (context menus)
//   Right Stick Click held 1 s           the panel back where it was placed (Recentre)
//   B                                    back (Escape: closes a menu or a dialog)
//   Stick Y (either stick)               scroll

#pragma once

#include <array>
#include <functional>
#include <optional>

#include "Common/CommonTypes.h"
#include "Common/VR/HomePanel.h"
#include "VideoCommon/VR/FrameUI/geometry.h"

namespace VR::UI
{
class HomeMirror
{
public:
  using Event = Common::VR::HomePanelEvent;

  struct Hand
  {
    bool active = false;  // the aim pose is good
    FrameXr::Input::Posef aim;
    float trigger = 0.0f;
    float stick_y = 0.0f;
  };
  struct Input
  {
    s64 time_ns = 0;
    std::array<Hand, 2> hands;
    bool a = false;
    bool b = false;
    bool right_stick_click = false;
    float right_stick_x = 0.0f;
    // A grip moves the panel (VrUi): no pointing meanwhile.
    bool moving = false;
  };
  struct Result
  {
    // Where the pointer is on the panel, for the beam's dot.
    std::optional<FrameXr::Input::Vec3f> cursor;
    int hand = -1;
    // Right Stick Click held: the panel goes back where it was placed.
    bool recentre = false;
  };

  explicit HomeMirror(std::function<void(const Event&)> send) : m_send(std::move(send)) {}

  // Once a frame while the panel is shown.
  Result Update(const FrameXr::Input::PanelQuad& quad, const Input& in);
  // The panel is gone: a held button is let go and the pointer leaves.
  void Hide();

private:
  void Send(const Event& event) { m_send(event); }

  std::function<void(const Event&)> m_send;
  bool m_shown = false;
  int m_active_hand = 1;
  std::array<bool, 2> m_trigger_down{};
  bool m_left_down = false;
  bool m_pointer_in = false;
  float m_last_u = 0.0f;
  float m_last_v = 0.0f;
  bool m_sticky = false;
  float m_sticky_u = 0.0f;
  float m_sticky_v = 0.0f;
  s64 m_sticky_until = 0;
  s64 m_press_hold_until = 0;
  bool m_prev_a = true;
  bool m_prev_b = true;
  bool m_prev_stick_click = true;
  bool m_stick_click_valid = false;
  s64 m_stick_click_since = 0;
  float m_wheel = 0.0f;
  s64 m_last_time = 0;
};
}  // namespace VR::UI
