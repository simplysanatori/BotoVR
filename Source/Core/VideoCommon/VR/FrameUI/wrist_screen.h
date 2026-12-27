// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version

// The Secondary Screen on the wrist of the hand you don't aim with (Screen Layout: Wrist), from Azahar
// for Frame. No OpenXR calls here (unit tested in VRSecondScreenTest.cpp).
//
//   - On the left wrist it sits where the wrist stats do (stats_place.h WristLocalPose); on the right
//     one it is that pose mirrored across the controller's middle, turned so the picture stays upright
//     and reads left to right.
//   - It shows while it faces the eyes (WristShown). Hidden it is neither drawn nor touched, so a
//     trigger pulled with the wrist down is the game's as always.
//   - Stats On Wrist is always on the left controller: with the screen there too, the screen moves
//     along the forearm toward the elbow.

#pragma once

#include "VideoCommon/VR/FrameUI/geometry.h"
#include "VideoCommon/VR/FrameUI/stats_place.h"

namespace FrameXr::Vis {

enum class WristHand { Left, Right };

/// Its width on the wrist at size 1.
constexpr float kWristScreenWidth = 0.10f;
/// Arm Position in centimetres: 0 is 12 cm from the wrist toward the hand, above 0 further toward the
/// hand, below 0 toward the elbow (-12 is the wrist itself).
constexpr int kArmPositionMin = -12, kArmPositionMax = 12;

struct WristAt {
    float angle_deg = 0.0f; ///< round the wrist, from its back over the thumb's side
    int arm_cm = 0;         ///< Arm Position
};

/// How far toward the elbow a screen `width` wide moves beside the wrist stats: half of each panel's
/// length along the forearm and a 1 cm gap.
constexpr float WristScreenBesideStats(float width) {
    return 0.5f * kWristWidth + 0.5f * width + 0.01f;
}

/// The screen's pose in that controller's aim space (+X the way the picture reads, +Y its top, +Z its
/// front).
Input::Posef WristScreenLocalPose(WristHand hand, bool beside_stats, float width, WristAt at);
/// The same in the room for that controller's aim pose.
Input::Posef WristScreenPose(const Input::Posef& aim, WristHand hand, bool beside_stats, float width,
                             WristAt at);

/// The quarter turns (0 to 3, counterclockwise as seen) that put the picture's top nearest to `head_up`
/// as seen on `panel`; `now` stays until it is `keep_deg` off. While it shows it turns only when it lies
/// on its head (kUprightShownDeg): a hand turned to look at it, or to touch it, flips nothing.
constexpr float kUprightDeg = 60.0f, kUprightShownDeg = 125.0f;
int UprightTurns(const Input::Posef& panel, const Input::Vec3f& head_up, int now, float keep_deg);
/// `panel` turned that many quarters about its front.
Input::Posef TurnedQuarters(const Input::Posef& panel, int turns);

/// Each display frame: where it is and whether it shows.
class WristScreen {
public:
    struct Out {
        bool shown = false;
        Input::Posef pose{};
    };
    Out Update(const Input::Posef& aim, WristHand hand, bool beside_stats, float width, WristAt at,
               const Input::Posef& head);
    void Reset() {
        shown_ = false;
        turns_ = 0;
    }

private:
    bool shown_ = false;
    int turns_ = 0;
};

} // namespace FrameXr::Vis
