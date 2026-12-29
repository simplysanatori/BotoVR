// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version

#include "VideoCommon/VR/FrameUI/screen_rig.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

namespace FrameXr::Input::ScreenRig {

namespace {
constexpr float kDegToRad = 3.14159265f / 180.0f;

Quatf Slerp(const Quatf& from, Quatf to, float t) {
    float dot = from.x * to.x + from.y * to.y + from.z * to.z + from.w * to.w;
    if (dot < 0.0f) {
        to = {-to.x, -to.y, -to.z, -to.w};
        dot = -dot;
    }
    float a = 1.0f - t, b = t;
    if (dot < 0.9995f) {
        const float angle = std::acos(dot);
        a = std::sin(angle * a) / std::sin(angle);
        b = std::sin(angle * b) / std::sin(angle);
    }
    return Normalized({from.x * a + to.x * b, from.y * a + to.y * b, from.z * a + to.z * b,
                       from.w * a + to.w * b});
}
} // namespace

float ClampSecondScale(float scale) {
    return std::isfinite(scale) ? std::clamp(scale, kMinSecondScale, kMaxScale) : 1.0f;
}

float SecondScaleWithStick(float scale, float stick_x, float dt, float threshold) {
    if (!(std::abs(stick_x) > threshold)) {
        return ClampSecondScale(scale);
    }
    return ClampSecondScale(scale * std::exp(stick_x * kScaleRate * std::clamp(dt, 0.0f, 0.1f)));
}

Vec3f BottomOffset(float main_height, float second_height, float main_distance) {
    // 0.25 m below the main screen's bottom edge; down its tilt from there by what it is taller
    // than kBottomHeight.
    const float down = (second_height - kBottomHeight) * 0.5f * std::cos(kBottomPitch);
    return {0.0f, -(main_height * 0.5f + (kBottomBelow - kTopHalfHeight) + down),
            std::min(kBottomNearer + down, main_distance * 0.5f)};
}

Posef BottomFromTop(const Posef& top, float main_height, float second_height) {
    const Quatf pitch{std::sin(kBottomPitch / 2), 0.0f, 0.0f, std::cos(kBottomPitch / 2)};
    Posef b;
    b.position =
        top.position + Rotate(top.orientation,
                              BottomOffset(main_height, second_height, Length(top.position)));
    b.orientation = Normalized(Multiply(top.orientation, pitch));
    return b;
}

Posef SecondFromMain(const Posef& main, float main_width, float second_width, uint32_t layout,
                     float main_height, float second_height, float gap_deg) {
    const float gap = std::clamp(std::isfinite(gap_deg) ? gap_deg : 0.0f, 0.0f,
                                 static_cast<float>(kMaxScreenGapDeg)) *
                      kDegToRad;
    if (layout != kLayoutSideBySide) {
        const Posef below = BottomFromTop(main, main_height, second_height);
        if (gap <= 0.0f) {
            return below;
        }
        // Down about the viewer (the LOCAL origin), about the main screen's own sideways axis.
        const Vec3f axis = Normalized(Rotate(main.orientation, Vec3f{1.0f, 0.0f, 0.0f}));
        const float h = -gap * 0.5f;
        const Quatf turn{axis.x * std::sin(h), axis.y * std::sin(h), axis.z * std::sin(h),
                         std::cos(h)};
        return Posef{Normalized(Multiply(turn, below.orientation)), Rotate(turn, below.position)};
    }
    const float horizontal = std::max(std::hypot(main.position.x, main.position.z), 0.1f);
    // The arc between the two middles, on the circle at the main screen's horizontal distance.
    // Boto VR: a very large pair of screens doesn't go round to the back.
    const float angle =
        std::min((main_width * 0.5f + kSideGap + second_width * 0.5f) / horizontal + gap, 2.6f);
    // Turned to the right about +Y: a negative angle (right-handed, Y up, -Z ahead).
    const Quatf turn{0.0f, std::sin(-angle / 2), 0.0f, std::cos(-angle / 2)};
    Posef s;
    s.position = Rotate(turn, main.position);
    s.orientation = Normalized(Multiply(turn, main.orientation));
    return s;
}

float GapTurnDeg(float setting_deg) {
    return std::isfinite(setting_deg)
               ? std::max(setting_deg - static_cast<float>(kScreenGapDefaultDeg), 0.0f)
               : 0.0f;
}

float JoinShare(float setting_deg) {
    return std::isfinite(setting_deg)
               ? std::clamp(1.0f - setting_deg / static_cast<float>(kScreenGapDefaultDeg), 0.0f,
                            1.0f)
               : 0.0f;
}

Linked PlaceLinked(const LinkedIn& in) {
    const float s = std::clamp(in.share, 0.0f, 1.0f);
    // Boto VR: a wide main screen bent a lot reaches over the second one at the layout's own place
    // too, so there it goes through the check at the end as well.
    if (s <= 0.0f && in.main_curve_radius <= 0.0f) {
        return {in.apart, 1.0f, 0.0f};
    }
    const bool side = in.layout == kLayoutSideBySide;
    const float curvature = in.main_curve_radius > 0.0f ? 1.0f / in.main_curve_radius : 0.0f;
    // The frame of the main screen's surface `arc` along it from its middle, and back.
    const auto along = [](const Posef& from, float k, float arc) {
        const float a = k * arc;
        // x = sin(a) / k, z = (1 - cos(a)) / k, steady towards k = 0
        const float x = std::abs(a) > 1e-3f ? std::sin(a) / k : arc * (1.0f - a * a / 6.0f);
        const float z = std::abs(a) > 1e-3f ? (1.0f - std::cos(a)) / k : arc * a * 0.5f;
        const Quatf turn{0.0f, std::sin(-a / 2), 0.0f, std::cos(-a / 2)};
        return Posef{Normalized(Multiply(from.orientation, turn)),
                     from.position + Rotate(from.orientation, Vec3f{x, 0.0f, z})};
    };
    const float overlap = in.overlap * s;
    const Posef joined =
        side ? along(in.main, curvature, in.main_width * 0.5f - overlap)
             : Posef{in.main.orientation,
                     Transform(in.main, {0.0f, -in.main_height * 0.5f + overlap, 0.0f})};
    const Vec3f apart_edge =
        Transform(in.apart, side ? Vec3f{-in.apart_width * 0.5f, 0.0f, 0.0f}
                                 : Vec3f{0.0f, in.apart_height * 0.5f, 0.0f});
    Linked out;
    out.size = 1.0f + (in.join_size - 1.0f) * s;
    const float k = curvature * s;
    out.curve_radius = k > 0.0f ? 1.0f / k : 0.0f;
    const Posef edge{Slerp(in.apart.orientation, joined.orientation, s),
                     apart_edge + (joined.position - apart_edge) * s};
    if (side) {
        out.pose = along(edge, k, in.apart_width * out.size * 0.5f);
    } else {
        out.pose = {edge.orientation,
                    Transform(edge, {0.0f, -in.apart_height * out.size * 0.5f, 0.0f})};
    }
    if (s >= 1.0f) {
        return out;
    }
    // Between, a bent main screen's corners can reach over that edge as you see it: what is
    // missing to half a degree (less towards both ends) is turned away about the viewer, as
    // SecondFromMain does. Both edges as that turn sees them: `across` it keeps, `away` it changes.
    struct Seen {
        float across, away;
    };
    using Edge = std::array<Seen, 65>;
    const Quatf& m = in.main.orientation;
    const Quatf to_main{-m.x, -m.y, -m.z, m.w};
    const auto seen = [&](const Posef& pose, float k2, float x0, float x1, float y0, float y1) {
        Edge out_edge;
        for (std::size_t i = 0; i < out_edge.size(); ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(out_edge.size() - 1);
            const Vec3f v = Rotate(to_main, Transform(along(pose, k2, x0 + (x1 - x0) * t),
                                                      {0.0f, y0 + (y1 - y0) * t, 0.0f}));
            const float n = std::max(Length(v), 1e-3f);
            out_edge[i] = side ? Seen{v.y / n, std::atan2(v.x, -v.z)}
                               : Seen{v.x / n, std::atan2(-v.y, -v.z)};
        }
        std::sort(out_edge.begin(), out_edge.end(),
                  [](const Seen& a, const Seen& b) { return a.across < b.across; });
        return out_edge;
    };
    const auto away_at = [](const Edge& e, float across) -> std::optional<float> {
        for (std::size_t i = 1; i < e.size(); ++i) {
            if (across >= e[i - 1].across && across <= e[i].across) {
                const float span = e[i].across - e[i - 1].across;
                const float t = span > 0.0f ? (across - e[i - 1].across) / span : 0.0f;
                return e[i - 1].away + (e[i].away - e[i - 1].away) * t;
            }
        }
        return std::nullopt;
    };
    const float mw = in.main_width * 0.5f, mh = in.main_height * 0.5f;
    const float sw = in.apart_width * out.size * 0.5f, sh = in.apart_height * out.size * 0.5f;
    const Edge main_edge = side ? seen(in.main, curvature, mw, mw, -mh, mh)
                                : seen(in.main, curvature, -mw, mw, -mh, -mh);
    const Edge second_edge =
        side ? seen(out.pose, k, -sw, -sw, -sh, sh) : seen(out.pose, k, -sw, sw, sh, sh);
    const float apart = 0.5f * kDegToRad * 4.0f * s * (1.0f - s);
    float over = s <= 0.0f ? -1.0f : 0.0f;
    for (const Seen& p : main_edge) {
        if (const auto other = away_at(second_edge, p.across)) {
            over = std::max(over, p.away - *other + apart);
        }
    }
    for (const Seen& p : second_edge) {
        if (const auto other = away_at(main_edge, p.across)) {
            over = std::max(over, *other - p.away + apart);
        }
    }
    if (s <= 0.0f) {
        // Boto VR: tilted back, the second screen looks wider further down: its sides can be under a
        // lower part of the bent edge than its top is.
        if (!side) {
            for (const float x : {-sw, sw}) {
                for (const Seen& p : seen(out.pose, k, x, x, -sh, sh)) {
                    if (const auto other = away_at(main_edge, p.across)) {
                        over = std::max(over, *other - p.away);
                    }
                }
            }
        }
        // And each eye sees it from a little to the side.
        over += 1.5f * kDegToRad;
        out.pose = in.apart;
    }
    if (over > 0.0f) {
        const Vec3f axis = Rotate(m, side ? Vec3f{0.0f, 1.0f, 0.0f} : Vec3f{1.0f, 0.0f, 0.0f});
        const float h = -over * 0.5f;
        const Quatf turn{axis.x * std::sin(h), axis.y * std::sin(h), axis.z * std::sin(h),
                         std::cos(h)};
        out.pose = {Normalized(Multiply(turn, out.pose.orientation)),
                    Rotate(turn, out.pose.position)};
    }
    return out;
}

} // namespace FrameXr::Input::ScreenRig
