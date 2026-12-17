// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// SPDX-License-Identifier: GPL-3.0-or-later

#include "VideoCommon/VR/FrameUI/achievement_place.h"

#include <algorithm>
#include <cmath>
#include <functional>

namespace FrameXr::Achievements {

using Input::Posef;
using Input::Quatf;
using Input::Vec3f;

namespace {

constexpr float kPi = 3.14159265f;
/// The immersive spots' angles from the view's centre (degrees).
constexpr float kYawDeg = 18.0f;
constexpr float kPitchDeg = 12.0f;

float Radians(float deg) {
    return deg * kPi / 180.0f;
}

} // namespace

std::optional<Spot> SpotFromIndex(int index) {
    if (index < 0 || index >= kSpotCount) {
        return std::nullopt;
    }
    return static_cast<Spot>(index);
}

SpotSigns SignsOf(Spot spot) {
    switch (spot) {
    case Spot::TopLeft:
        return {-1, 1};
    case Spot::TopMiddle:
        return {0, 1};
    case Spot::TopRight:
        return {1, 1};
    case Spot::Centre:
        return {0, 0};
    case Spot::BottomLeft:
        return {-1, -1};
    case Spot::BottomMiddle:
        return {0, -1};
    case Spot::BottomRight:
        return {1, -1};
    }
    return {0, 0};
}

Toast::Placed OnScreenSpot(const Posef& screen, Spot spot, float width, float height,
                           float curve_radius, float aspect, float share) {
    Toast::Placed out;
    const float inset = height * Toast::kScreenInset;
    out.height = height * share;
    out.width = out.height * aspect;
    const float room = width - 2.0f * inset;
    if (out.width > room && room > 0.0f) {
        const float s = room / out.width;
        out.width *= s;
        out.height *= s;
    }
    // Centred in the room each way the spot is: the card's edge sits `inset` in from the screen's.
    const SpotSigns signs = SignsOf(spot);
    const float x = static_cast<float>(signs.across) * (width * 0.5f - inset - out.width * 0.5f);
    const float y = static_cast<float>(signs.up) * (height * 0.5f - inset - out.height * 0.5f);
    Vec3f local{x, y, Toast::CurveLift(out.width, curve_radius)};
    Quatf turn{};
    if (curve_radius > 0.0f) {
        // As Toast::OnScreen: on the cylinder's arc at x, the ends of the flat card lifted off
        // the curve by their sagitta, so the whole card is in front of it.
        const float phi = x / curve_radius;
        const float r = curve_radius - Toast::CurveLift(out.width, curve_radius);
        local = {r * std::sin(phi), y, curve_radius - r * std::cos(phi)};
        turn = {0.0f, std::sin(-phi * 0.5f), 0.0f, std::cos(-phi * 0.5f)};
    }
    out.pose.orientation = Input::Normalized(Input::Multiply(screen.orientation, turn));
    out.pose.position = Input::Transform(screen, local);
    return out;
}

Quatf YawOnly(const Quatf& head) {
    // Where the head looks, along -Z, flattened: its yaw is atan2(-x, -z).
    const Vec3f fwd = Input::Transform({head, {}}, {0.0f, 0.0f, -1.0f});
    const float yaw = std::atan2(-fwd.x, -fwd.z);
    return {0.0f, std::sin(yaw * 0.5f), 0.0f, std::cos(yaw * 0.5f)};
}

Toast::Placed ImmersiveSpot(const Posef& head, Spot spot, float distance, float width,
                            float aspect) {
    Toast::Placed out;
    out.width = width;
    out.height = width / aspect;
    const SpotSigns signs = SignsOf(spot);
    const Quatf yaw = YawOnly(head.orientation);
    // The card's place in a frame that turns with the head's yaw only.
    const float x = distance * std::tan(Radians(static_cast<float>(signs.across) * kYawDeg));
    const float y = distance * std::tan(Radians(static_cast<float>(signs.up) * kPitchDeg));
    const Posef anchor{yaw, head.position};
    out.pose.position = Input::Transform(anchor, {x, y, -distance});
    // The quad's front (+Z) faces the player: the head's yaw alone.
    out.pose.orientation = yaw;
    return out;
}

namespace {

// The card at `spot` if it is wholly in view, else the Centre spot (the last resort, even if it
// is not in view either).
Resolved Choose(const std::array<Vis::EyeFov, 2>& eyes, const std::function<Toast::Placed(Spot)>& place,
                Spot spot) {
    const Toast::Placed asked = place(spot);
    if (Toast::InView(eyes, asked)) {
        return {asked, Used::Spot};
    }
    return {place(Spot::Centre), Used::Centre};
}

} // namespace

Resolved ResolveOnScreen(const std::array<Vis::EyeFov, 2>& eyes, const Posef& screen, Spot spot,
                         float width, float height, float curve_radius, float aspect) {
    return Choose(
        eyes,
        [&](Spot s) { return OnScreenSpot(screen, s, width, height, curve_radius, aspect); }, spot);
}

Resolved ResolveImmersive(const std::array<Vis::EyeFov, 2>& eyes, const Posef& head, Spot spot,
                          float width, float aspect) {
    const Toast::Placed asked = ImmersiveSpot(head, spot, kImmersiveDistance, width, aspect);
    if (Toast::InView(eyes, asked)) {
        return {asked, Used::Spot};
    }
    const Toast::Placed centre = ImmersiveSpot(head, Spot::Centre, kImmersiveDistance, width, aspect);
    if (Toast::InView(eyes, centre)) {
        return {centre, Used::Centre};
    }
    // Last resort: the same card, ahead and farther off, so that it is in view whatever the spot.
    const float scale = kImmersiveFarDistance / kImmersiveDistance;
    return {ImmersiveSpot(head, Spot::Centre, kImmersiveFarDistance, width * scale, aspect),
            Used::Ahead};
}

Posef FollowStep(const Posef& current, const Posef& target, float dt_s) {
    const float dt = std::clamp(dt_s, 0.0f, 0.25f);
    const float a = 1.0f - std::exp(-kFollowRate * dt);
    Posef out;
    out.position = {current.position.x + (target.position.x - current.position.x) * a,
                    current.position.y + (target.position.y - current.position.y) * a,
                    current.position.z + (target.position.z - current.position.z) * a};
    // Normalised lerp, the short way round.
    Quatf t = target.orientation;
    const float dot = current.orientation.x * t.x + current.orientation.y * t.y +
                      current.orientation.z * t.z + current.orientation.w * t.w;
    if (dot < 0.0f) {
        t = {-t.x, -t.y, -t.z, -t.w};
    }
    const Quatf& c = current.orientation;
    out.orientation = Input::Normalized(Quatf{c.x + (t.x - c.x) * a, c.y + (t.y - c.y) * a,
                                              c.z + (t.z - c.z) * a, c.w + (t.w - c.w) * a});
    return out;
}

} // namespace FrameXr::Achievements
