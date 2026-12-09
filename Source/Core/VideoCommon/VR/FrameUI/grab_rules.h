// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <algorithm>
#include <cmath>
#include <optional>

#include "Common/CommonTypes.h"
#include "VideoCommon/VR/FrameUI/geometry.h"

// The grips' rules outside a game's controls, from Azahar VR (controls.cpp MoveMenuByGrip,
// immersive_names.h): the VR menu held by a grip, World Scale with a grip and the stick in
// Immersive, and how often their toasts change. No OpenXR here (unit tested).
namespace VR::UI::GrabRules
{
// The menu held by a grip: not into the head, nor out of reach of the beams' clicks.
constexpr float MENU_NEAREST = 0.6f;
// Where the menu opens: 1.2 m ahead, or 0.2 m nearer than the screen, not nearer than MENU_NEAREST.
// Its size goes with its distance, so it looks the same. Azahar VR's EnterMenu.
constexpr float MENU_OPEN_DISTANCE = 1.2f;
inline float MenuOpenDistance(std::optional<float> screen)
{
  if (!screen)
    return MENU_OPEN_DISTANCE;
  return std::clamp(std::min(MENU_OPEN_DISTANCE, *screen - 0.2f), MENU_NEAREST,
                    MENU_OPEN_DISTANCE);
}
constexpr float MENU_FARTHEST = 3.0f;

// Where the menu is while a hand holds it: kept at `local` in that hand's aim space, turned to the
// head.
inline FrameXr::Input::Posef HeldMenuPose(const FrameXr::Input::Posef& aim,
                                          const FrameXr::Input::Vec3f& local,
                                          const FrameXr::Input::Vec3f& head)
{
  using namespace FrameXr::Input;
  Vec3f at = Transform(aim, local);
  const Vec3f from_head = at - head;
  const float d = Length(from_head);
  if (d > 1e-3f)
    at = head + from_head * (std::clamp(d, MENU_NEAREST, MENU_FARTHEST) / d);
  return {FaceViewer(at, head, {0.0f, 1.0f, 0.0f}), at};
}

// How far a stick goes before it counts (Azahar VR's).
constexpr float STICK_THRESHOLD = 0.5f;

// World Scale (game units per metre) with a grip held and that hand's stick: up makes the world
// bigger, so fewer units to a metre. Azahar VR's rate.
constexpr float WORLD_SCALE_RATE = 1.0f;

inline float WorldScaleAfterStick(float units_per_metre, float stick_y, float dt, float minimum,
                                  float maximum)
{
  if (std::abs(stick_y) <= STICK_THRESHOLD)
    return units_per_metre;
  dt = std::clamp(dt, 0.0f, 0.1f);
  const float value = units_per_metre * std::exp(-stick_y * WORLD_SCALE_RATE * dt);
  return std::clamp(value, minimum, maximum);
}

// "Screen Size: 137%": the screen's height over the default one.
inline int ScreenSizePercent(float height, float default_height)
{
  return default_height > 0.0f ? static_cast<int>(std::lround(height / default_height * 100.0f)) :
                                 100;
}

// How often a toast that follows a held control may change: every change redraws the toast and
// uploads it (Azahar VR's WorldScaleToastGate). The config is written as often.
constexpr s64 TOAST_INTERVAL_NS = 80'000'000;

template <typename T>
struct ToastGate
{
  std::optional<T> shown;
  s64 last_ns = 0;

  bool Due(const T& value, s64 now_ns)
  {
    if (shown == value || (shown && now_ns - last_ns < TOAST_INTERVAL_NS))
      return false;
    shown = value;
    last_ns = now_ns;
    return true;
  }
  void Reset() { *this = {}; }
};

// Controllers without a D-Pad, while a grip moves the screen: the other hand's stick is the D-Pad,
// four ways (Azahar VR's Move Screens).
struct StickDpad
{
  bool up = false;
  bool down = false;
  bool left = false;
  bool right = false;
};

inline StickDpad DpadOfStick(float x, float y)
{
  StickDpad dpad;
  if (std::max(std::abs(x), std::abs(y)) < STICK_THRESHOLD)
    return dpad;
  if (std::abs(x) > std::abs(y))
    (x > 0.0f ? dpad.right : dpad.left) = true;
  else
    (y > 0.0f ? dpad.up : dpad.down) = true;
  return dpad;
}
}  // namespace VR::UI::GrabRules
