// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// SPDX-License-Identifier: GPL-3.0-or-later

// Where the achievement pop-up goes: one of seven spots, on the game screen in Stereoscopic 3D
// (in the screen's plane, on its curve when it is curved, as toast_corner.h does for the corner)
// or in the player's view in Immersive. Pure maths with no OpenXR calls (unit tested in
// AchievementPlaceTest.cpp). Takes no emulator types.

#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <optional>

#include "VideoCommon/VR/FrameUI/geometry.h"
#include "VideoCommon/VR/FrameUI/toast_corner.h"
#include "VideoCommon/VR/FrameUI/types.h"

namespace FrameXr::Achievements {

namespace Vis = FrameXr::Vis;
namespace Toast = FrameXr::Vis::Toast;

/// Where the pop-up goes. The values are the saved setting's, so keep them in this order.
enum class Spot : uint8_t {
    TopLeft = 0,
    TopMiddle = 1,
    TopRight = 2,
    Centre = 3,
    BottomLeft = 4,
    BottomMiddle = 5,
    BottomRight = 6,
};
constexpr int kSpotCount = 7;

/// The spot for a saved setting value, or nothing when it is out of range.
std::optional<Spot> SpotFromIndex(int index);

/// Which way a spot is across the screen: -1 left, 0 middle, +1 right; and up: -1 bottom, 0
/// middle, +1 top.
struct SpotSigns {
    int across = 0;
    int up = 0;
};
SpotSigns SignsOf(Spot spot);

/// On a screen centred at `screen`, `width` x `height` metres, flat or (`curve_radius` above 0) a
/// cylinder of that radius as ScreenRig::CylinderFor makes it: a card `share` of the screen's
/// height, `aspect` wide per high, at `spot`, just inside the screen's edges. The same maths as
/// Toast::OnScreen (toast_corner.h), generalised to every spot, which it is for TopRight.
Toast::Placed OnScreenSpot(const Input::Posef& screen, Spot spot, float width, float height,
                           float curve_radius, float aspect,
                           float share = Toast::kToastHeight);

/// Immersive: the spot in the player's view, `distance` metres ahead of the head. The spots sit
/// 18 degrees left or right and 12 degrees up or down of the view's centre. The card faces the
/// player and turns only with the head's yaw, so a tilted head does not tilt it. `width` metres
/// across, `aspect` wide per high.
Toast::Placed ImmersiveSpot(const Input::Posef& head, Spot spot, float distance, float width,
                            float aspect);

/// The head's yaw as a rotation about +Y alone (the anchor of the immersive card).
Input::Quatf YawOnly(const Input::Quatf& head);

/// Immersive distances: the spot itself, and the farther "ahead" last resort.
constexpr float kImmersiveDistance = 1.6f;
constexpr float kImmersiveFarDistance = 2.5f;
/// The card's width in immersive (metres at kImmersiveDistance): about 18 degrees across.
constexpr float kImmersiveWidth = 0.5f;

/// What a placement ended up as: the spot asked for, or the fallback when it was not in view.
enum class Used : uint8_t { Spot, Centre, Ahead };

struct Resolved {
    Toast::Placed placed;
    Used used = Used::Spot;
};

/// Screen placement that falls back to the Centre spot when the card at `spot` is not wholly
/// in both eyes' view (Toast::InView, with a margin). Centre is the last resort even if it is
/// not in view either.
Resolved ResolveOnScreen(const std::array<Vis::EyeFov, 2>& eyes, const Input::Posef& screen,
                         Spot spot, float width, float height, float curve_radius, float aspect);

/// Immersive placement with the same fallback: the spot, then the Centre at kImmersiveDistance,
/// then the Centre at kImmersiveFarDistance (used even when not in view).
Resolved ResolveImmersive(const std::array<Vis::EyeFov, 2>& eyes, const Input::Posef& head,
                          Spot spot, float width, float aspect);

/// How fast the immersive card follows the head: the share of the gap closed each second. A
/// time constant of about a third of a second: it lags the head but never falls behind far.
constexpr float kFollowRate = 3.0f;

/// The card's pose one frame later, moving from `current` towards `target` (position and
/// orientation) by the share of the gap that `dt_s` seconds close at kFollowRate. A step of
/// zero, or a first frame with current == target, changes nothing. Pure.
Input::Posef FollowStep(const Input::Posef& current, const Input::Posef& target, float dt_s);

} // namespace FrameXr::Achievements
