// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version

#pragma once

#include <cstdint>

#include "VideoCommon/VR/FrameUI/geometry.h"

// Where a second screen (the Wii U GamePad's) goes for the main one: Azahar VR's input/screen_rig,
// without its main screen, whose place is ScreenPlacement here. No OpenXR calls (unit tested in
// VRSecondScreenTest.cpp).
//
// Everything is in the viewer's space: the origin is the anchor's head, -Z ahead, metres.
namespace FrameXr::Input::ScreenRig {

/// The secondary screen's scale, times its normal size (Azahar VR's 25% to 1000%).
inline constexpr float kMinSecondScale = 0.25f;
inline constexpr float kMaxScale = 10.0f;
/// Full stick sideways: the scale changes by e^(rate x seconds).
inline constexpr float kScaleRate = 0.5f;
/// The second screen at scale 1 (CitraVR GameSurfaceLayer.cpp:125-139): its top edge 0.25 m below
/// the main one's bottom edge, 0.5 m nearer, tilted back 45 degrees.
inline constexpr float kBottomBelow = 0.75f;
inline constexpr float kBottomNearer = 0.5f;
inline constexpr float kBottomPitch = -0.785398163f;
inline constexpr float kTopHalfHeight = 0.5f;
/// Its height: the 3DS's too. The GamePad's 16:9 makes it 1 m wide.
inline constexpr float kBottomHeight = 0.5625f;

float ClampSecondScale(float scale);
/// The scale after `dt` seconds of the stick at `stick_x` (-1..1; within `threshold` nothing).
float SecondScaleWithStick(float scale, float stick_x, float dt, float threshold);

/// Where the second screen goes in the main one's frame. Boto VR: a main screen closer than Azahar
/// VR lets it come (1 m) brings the second one no nearer than half way.
Vec3f BottomOffset(float main_height, float second_height, float main_distance);
Posef BottomFromTop(const Posef& top, float main_height, float second_height);

// ---- Screen Layout ----------------------------------------------------------------------------
//
// Stacked is BottomFromTop; Side by Side is the main screen turned about the viewer far enough
// that the second one sits kSideGap to the right of it, at the same distance and height, facing
// you as the main one does, not tilted back.

inline constexpr uint32_t kLayoutStacked = 0;
inline constexpr uint32_t kLayoutSideBySide = 1;
/// On the left hand's wrist (wrist_screen.h); Stacked's place here, for when that is not to be had.
inline constexpr uint32_t kLayoutWrist = 2;
/// The gap between the main screen's right edge and the second screen's left edge, in metres.
inline constexpr float kSideGap = 0.1f;

/// Screen Gap: the second screen's distance from the main one in degrees, as a nominal number:
/// kScreenGapDefaultDeg is the layout's own place, more turns the second screen further away about
/// the viewer by the difference, and less brings it into the main screen's own plane (or cylinder),
/// where 0 joins their edges (PlaceLinked).
inline constexpr uint32_t kMaxScreenGapDeg = 20;
inline constexpr uint32_t kScreenGapDefaultDeg = 4;
/// What SecondFromMain turns the second screen by at this setting (0 up to the default).
float GapTurnDeg(float setting_deg);
/// 1: the screens are joined, 0: the layout's own place (or further), between: part of the way.
float JoinShare(float setting_deg);

/// The second screen's pose for the main one's pose, `gap_deg` (GapTurnDeg) further away: down
/// about the viewer when stacked, to the right when side by side. It keeps its distance and tilt.
Posef SecondFromMain(const Posef& main, float main_width, float second_width, uint32_t layout,
                     float main_height, float second_height, float gap_deg = 0.0f);

/// Joined edges overlap by this much (metres), far less than a pixel, so rounding leaves no crack
/// between the two layers.
inline constexpr float kJoinOverlap = 0.00005f;

/// The linked second screen: its pose, its size times the one at the layout's own place, and the
/// radius it is bent with (0: flat).
struct Linked {
    Posef pose;
    float size = 1.0f;
    float curve_radius = 0.0f;
};
/// What PlaceLinked goes by.
struct LinkedIn {
    Posef main;
    float main_width = 0.0f, main_height = 0.0f;
    float main_curve_radius = 0.0f; ///< 0: flat
    Posef apart;                    ///< SecondFromMain
    float apart_width = 0.0f, apart_height = 0.0f;
    float join_size = 1.0f; ///< the second screen's size when joined, times the apart one
    float overlap = kJoinOverlap; ///< of the joined edges (metres)
    uint32_t layout = kLayoutStacked;
    float share = 0.0f; ///< JoinShare
};
/// At share 0 `apart` as it is, unless a bent main screen reaches over it. At 1 the second screen carries the main one on, in its plane or on
/// its cylinder, straight below it or straight right of it, centred and edge to edge. Between, the
/// edge of the second screen that is next to the main one goes straight from one place to the
/// other while the screen turns, bends and grows, and it is kept off the main one as you see them.
Linked PlaceLinked(const LinkedIn& in);

} // namespace FrameXr::Input::ScreenRig
