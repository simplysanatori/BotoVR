// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version

#include "VideoCommon/VR/FrameUI/wrist_screen.h"

#include <algorithm>
#include <cmath>

namespace FrameXr::Vis {

using Input::Posef;
using Input::Quatf;
using Input::Vec3f;

namespace {
/// The handle's middle across the controller, which the wrist's line runs through.
constexpr float kWristMiddleX = -0.0135f;
} // namespace

Posef WristScreenLocalPose(WristHand hand, bool beside_stats, float width, WristAt at) {
    Posef p = WristLocalPose(); // the left wrist's (stats_place.cpp says how it was found)
    const Vec3f toward_hand = Input::Rotate(p.orientation, {1.0f, 0.0f, 0.0f});
    if (beside_stats) {
        p.position = p.position - toward_hand * WristScreenBesideStats(width);
    }
    // Round the wrist's line (through the handle's middle, along the picture's own +X) and along it.
    // The picture keeps reading along the forearm and facing out.
    const Vec3f middle{kWristMiddleX, p.position.y, p.position.z};
    const float toward_hand_m =
        0.01f * static_cast<float>(12 + std::clamp(at.arm_cm, kArmPositionMin, kArmPositionMax));
    const float half = 0.5f * at.angle_deg * 3.14159265f / 180.0f;
    const float s = std::sin(half);
    const Quatf turn{toward_hand.x * s, toward_hand.y * s, toward_hand.z * s, std::cos(half)};
    p.position = middle + Input::Rotate(turn, p.position - middle) + toward_hand * toward_hand_m;
    p.orientation = Input::Normalized(Input::Multiply(turn, p.orientation));
    if (hand == WristHand::Right) {
        // Mirrored across the controller's middle (x to -x): the rotation M R M with M the mirror,
        // which is (x, -y, -z, w) for a quaternion. Its +X then points the mirror image of the left
        // one's other way (toward the elbow), which is what keeps the picture upright and reading left
        // to right on the right wrist; +Y and +Z are the mirror images of the left one's.
        p.position.x = -p.position.x;
        p.orientation = {p.orientation.x, -p.orientation.y, -p.orientation.z, p.orientation.w};
    }
    return p;
}

Posef WristScreenPose(const Posef& aim, WristHand hand, bool beside_stats, float width, WristAt at) {
    const Posef local = WristScreenLocalPose(hand, beside_stats, width, at);
    return {Input::Normalized(Input::Multiply(aim.orientation, local.orientation)),
            Input::Transform(aim, local.position)};
}

int UprightTurns(const Posef& panel, const Vec3f& head_up, int now, float keep_deg) {
    const float x = Input::Dot(head_up, Input::Rotate(panel.orientation, {1.0f, 0.0f, 0.0f}));
    const float y = Input::Dot(head_up, Input::Rotate(panel.orientation, {0.0f, 1.0f, 0.0f}));
    if (x * x + y * y < 0.04f) {
        return now; // seen edge on, or nothing to go by
    }
    const float turned = std::atan2(-x, y) * 180.0f / 3.14159265f; // the picture's top to it
    float off = turned - 90.0f * static_cast<float>(now);
    off -= 360.0f * std::round(off / 360.0f);
    if (std::abs(off) < keep_deg) {
        return now;
    }
    return (static_cast<int>(std::lround(turned / 90.0f)) + 4) % 4;
}

Posef TurnedQuarters(const Posef& panel, int turns) {
    const float half = 0.25f * 3.14159265f * static_cast<float>(turns);
    return {Input::Normalized(Input::Multiply(
                panel.orientation, Quatf{0.0f, 0.0f, std::sin(half), std::cos(half)})),
            panel.position};
}

WristScreen::Out WristScreen::Update(const Posef& aim, WristHand hand, bool beside_stats, float width,
                                     WristAt at, const Posef& head) {
    Out out;
    out.pose = WristScreenPose(aim, hand, beside_stats, width, at);
    turns_ = UprightTurns(out.pose, Input::Rotate(head.orientation, {0.0f, 1.0f, 0.0f}), turns_,
                          shown_ ? kUprightShownDeg : kUprightDeg);
    out.pose = TurnedQuarters(out.pose, turns_);
    shown_ = WristShown(WristFacingDeg(out.pose, head.position), shown_);
    out.shown = shown_;
    return out;
}

} // namespace FrameXr::Vis
