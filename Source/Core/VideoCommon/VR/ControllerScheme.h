// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#ifdef ENABLE_VR

#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>

#include "Common/CommonTypes.h"
#include "Common/VR/OpenXRInputState.h"

// Everything after the OpenXR actions is the Frame's controller: A, B, X, Y and Menu on the right,
// View and the D-Pad on the left, bumpers apart from the grips (PadFilter.h, the OpenXR pad device,
// the profiles). The other controllers are turned into it here, so all of that stays as it is.
// The layout is Azahar VR's for the same controllers (docs/QUEST.md has the table):
//
//   X and Y (left hand on Touch and Focus 3, left A and B on Index): X and Y.
//   Menu (left; the right one where a controller has it): Menu. Held 1 s: the VR menu.
//   Both stick clicks held: Menu too (Index has no Menu button).
//   Grips: the bumpers. With the VR menu open they are the grips, as on the Frame.
//   Right stick click: tapped, View (a tap: it never stops the game). Held 1 s: reset the screen.
//   Left stick click: tapped, the left stick is the D-Pad until the next tap. Held 1 s:
//   Stereoscopic 3D or Immersive.
//   Menu held with a grip or the right trigger: the Frame's View combinations
//   (PadFilter::SetMenuChords): right grip Quick Save, left grip Quick Load, trigger Fast Forward.
//
// The Frame's controller, or none yet, is left exactly as read. No OpenXR here (unit tested).
namespace VR
{
enum class ControllerScheme
{
  Frame,
  Touch,
  Index,
  Focus3,
};

// The scheme of an interaction profile path. Touch's for any profile without its own.
inline ControllerScheme SchemeForProfile(std::string_view profile)
{
  if (profile.empty() || profile == "/interaction_profiles/valve/frame_controller_valve" ||
      profile == "/interaction_profiles/valve/frame_controller")
  {
    return ControllerScheme::Frame;
  }
  if (profile == "/interaction_profiles/valve/index_controller")
    return ControllerScheme::Index;
  if (profile == "/interaction_profiles/htc/vive_focus3_controller")
    return ControllerScheme::Focus3;
  return ControllerScheme::Touch;
}

// The scheme of the Controllers setting (GFX_VR_CONTROLLERS), or the one detected for Automatic
// and an unknown value. Azahar VR's ChosenScheme.
inline ControllerScheme ChosenScheme(int setting, ControllerScheme detected)
{
  switch (setting)
  {
  case 1:
    return ControllerScheme::Frame;
  case 2:
    return ControllerScheme::Touch;
  case 3:
    return ControllerScheme::Index;
  case 4:
    return ControllerScheme::Focus3;
  default:
    return detected;
  }
}

class ControllerSchemeAdapter
{
public:
  using Controllers = std::array<Common::VR::OpenXRControllerState, 2>;

  // How far the stick goes before it is a D-Pad direction.
  static constexpr float DPAD_ON = 0.5f;

  // A stick click held this long is PadFilter's (reset the screen, or 3D and Immersive).
  static constexpr s64 STICK_HOLD_NS = 1'000'000'000;
  // How long a right stick tap holds View: PadFilter takes it as a tap.
  static constexpr s64 VIEW_PULSE_NS = 50'000'000;

  // Once a frame, on the controllers as read. `menu_open`: the VR menu has the controllers.
  void Apply(ControllerScheme scheme, Controllers* controllers, s64 now_ns, bool menu_open = false)
  {
    if (scheme == ControllerScheme::Frame)
    {
      *this = {};
      return;
    }

    auto& left = (*controllers)[0];
    auto& right = (*controllers)[1];

    // X and Y.
    right.frame_x_button = left.primary_button;
    right.frame_y_button = left.secondary_button;
    left.primary_button = false;
    left.secondary_button = false;
    left.frame_x_button = false;
    left.frame_y_button = false;

    // Menu. The system buttons are the headset's own.
    right.menu_button = left.menu_button || right.menu_button;
    left.menu_button = false;
    left.system_button = false;
    right.system_button = false;

    // Grips.
    for (auto* hand : {&left, &right})
    {
      hand->bumper_button = !menu_open && hand->squeeze_button;
      if (!menu_open)
      {
        hand->squeeze_button = false;
        hand->squeeze_value = 0.0f;
        hand->squeeze_force = 0.0f;
      }
    }

    // Stick clicks. Held, they go on as clicks for PadFilter's holds.
    const bool left_click = left.thumbstick_button;
    const bool right_click = right.thumbstick_button;
    left.view_button = false;
    right.view_button = false;

    // Both held: Menu. Neither click means anything else until both are let go.
    if (left_click && right_click)
      m_chord = true;
    else if (!left_click && !right_click)
      m_chord = false;
    if (m_chord)
    {
      right.menu_button |= left_click && right_click;
      left.thumbstick_button = false;
      right.thumbstick_button = false;
      m_clicks[0] = {left_click, true, m_clicks[0].since};
      m_clicks[1] = {right_click, true, m_clicks[1].since};
      ApplyDpad(&left);
      return;
    }

    if (Tapped(&m_clicks[1], right_click, now_ns))
      m_view_until = now_ns + VIEW_PULSE_NS;
    left.view_button = now_ns < m_view_until;

    if (Tapped(&m_clicks[0], left_click, now_ns))
      m_dpad = !m_dpad;

    ApplyDpad(&left);
  }

  bool IsStickDpad() const { return m_dpad; }

  // The session lost focus or the controllers changed: nothing held counts any more.
  void Reset() { *this = {}; }

private:
  struct Click
  {
    bool down = false;
    bool used = false;
    s64 since = 0;
  };

  // Let go before the hold.
  static bool Tapped(Click* click, bool down, s64 now_ns)
  {
    bool tapped = false;
    if (down && !click->down)
      *click = {true, false, now_ns};
    else if (!down && click->down)
      tapped = !click->used && now_ns - click->since < STICK_HOLD_NS;
    click->down = down;
    return tapped;
  }

  void ApplyDpad(Common::VR::OpenXRControllerState* left) const
  {
    left->dpad_up = left->dpad_down = left->dpad_left = left->dpad_right = false;
    if (!m_dpad)
      return;
    const float x = left->thumbstick_x;
    const float y = left->thumbstick_y;
    left->thumbstick_x = 0.0f;
    left->thumbstick_y = 0.0f;
    if (std::max(std::abs(x), std::abs(y)) < DPAD_ON)
      return;
    // Four ways: the stick's longer axis.
    if (std::abs(x) > std::abs(y))
      (x > 0.0f ? left->dpad_right : left->dpad_left) = true;
    else
      (y > 0.0f ? left->dpad_up : left->dpad_down) = true;
  }

  bool m_dpad = false;
  bool m_chord = false;
  s64 m_view_until = 0;
  std::array<Click, 2> m_clicks{};
};
}  // namespace VR

#endif  // ENABLE_VR
