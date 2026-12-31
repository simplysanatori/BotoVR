// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <optional>

#include "VideoCommon/VR/FrameUI/ScreenPlacement.h"
#include "VideoCommon/VR/FrameUI/geometry.h"
#include "VideoCommon/VR/FrameUI/screen_rig.h"

// The Secondary Screen, a Wii U game's GamePad, beside the main one: by Azahar VR's rules
// (screen_rig.h), or in a place of its own (Detach Screens). No OpenXR here (unit tested).
namespace VR::UI
{
// Its own place, and its size in either case.
struct SecondPlace
{
  // Detach Screens is on and a screen was held since: from then on it does not follow the main one.
  bool on_its_own = false;
  // As ScreenPlacement's.
  float distance = 2.0f;
  float yaw_deg = 0.0f;
  float pitch_deg = 0.0f;
  // Times its usual size (Secondary Screen Size).
  float scale = 1.0f;

  bool operator==(const SecondPlace&) const = default;
};

struct SecondLayout
{
  u32 layout = FrameXr::Input::ScreenRig::kLayoutStacked;                         // Screen Layout
  float gap = static_cast<float>(FrameXr::Input::ScreenRig::kScreenGapDefaultDeg);  // Screen Gap
};

// `aspect`: width / height of its picture.
FrameXr::Input::PanelQuad PlaceSecondScreen(const ScreenAnchor& anchor,
                                            const FrameXr::Input::PanelQuad& main,
                                            const SecondLayout& layout, const SecondPlace& place,
                                            float aspect);

// Where the player looks on a screen, from its upper left (0 to 1, and beyond next to it). Nothing where they
// look away from it. `gaze`: tangents of the head.
std::optional<std::array<float, 2>> PointOnScreen(const FrameXr::Input::Posef& head,
                                                  const std::array<float, 2>& gaze,
                                                  const FrameXr::Input::PanelQuad& screen);

// The eyes look at `second`, or right beside it. `gaze`: tangents of the head.
bool LooksAtSecondScreen(const FrameXr::Input::Posef& head, const std::array<float, 2>& gaze,
                         const FrameXr::Input::PanelQuad& second);

// On its own from here on, where it is now and as large. It faces the player then.
SecondPlace DetachSecondScreen(const ScreenAnchor& anchor, const FrameXr::Input::PanelQuad& second);

// For moving it as the main one is moved (ScreenGrab, MoveWithStick). The height is not used.
ScreenPlacement ToScreenPlacement(const SecondPlace& place);
SecondPlace WithScreenPlacement(SecondPlace place, const ScreenPlacement& placement);
}  // namespace VR::UI
