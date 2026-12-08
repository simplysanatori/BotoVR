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

}  // namespace VR::UI::GrabRules
