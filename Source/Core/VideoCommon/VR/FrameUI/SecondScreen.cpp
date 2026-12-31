// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include "VideoCommon/VR/FrameUI/SecondScreen.h"

#include <algorithm>
#include <cmath>

#include "VideoCommon/VR/FrameUI/gaze_dimmer.h"

namespace VR::UI
{
namespace Rig = FrameXr::Input::ScreenRig;
using FrameXr::Input::PanelQuad;
using FrameXr::Input::Posef;
using FrameXr::Input::Vec3f;

namespace
{
constexpr float DEGREES = 180.0f / 3.14159265f;
}

PanelQuad PlaceSecondScreen(const ScreenAnchor& anchor, const PanelQuad& main,
                            const SecondLayout& layout, const SecondPlace& place, float aspect)
{
  PanelQuad quad;
  quad.visible = main.visible;
  quad.height_m = Rig::kBottomHeight * Rig::ClampSecondScale(place.scale);
  quad.width_m = quad.height_m * aspect;
  if (place.on_its_own)
  {
    quad.pose = PlaceScreen(anchor, ToScreenPlacement(place));
    return quad;
  }

  // The rules are about a viewer at the origin. They only turn things about the viewer, so the
  // anchor's heading makes no difference.
  Rig::LinkedIn in;
  in.main = {main.pose.orientation, main.pose.position - anchor.position};
  in.main_width = main.width_m;
  in.main_height = main.height_m;
  in.main_curve_radius = main.curve_radius;
  in.apart = Rig::SecondFromMain(in.main, main.width_m, quad.width_m, layout.layout, main.height_m,
                                 quad.height_m, Rig::GapTurnDeg(layout.gap));
  in.apart_width = quad.width_m;
  in.apart_height = quad.height_m;
  in.join_size = main.height_m / quad.height_m;
  in.layout = layout.layout;
  in.share = Rig::JoinShare(layout.gap);
  const Rig::Linked linked = Rig::PlaceLinked(in);
  quad.pose = {linked.pose.orientation, linked.pose.position + anchor.position};
  quad.height_m *= linked.size;
  quad.width_m *= linked.size;
  quad.curve_radius = linked.curve_radius;
  return quad;
}

static FrameXr::Input::QuadHit HitOfGaze(const Posef& head, const std::array<float, 2>& gaze,
                                        const PanelQuad& screen)
{
  const Vec3f direction = FrameXr::Input::Normalized(Vec3f{gaze[0], gaze[1], -1.0f});
  return FrameXr::Input::IntersectQuad(
      {head.position, FrameXr::Input::Rotate(head.orientation, direction)}, screen);
}

std::optional<std::array<float, 2>> PointOnScreen(const Posef& head, const std::array<float, 2>& gaze,
                                                  const PanelQuad& screen)
{
  const FrameXr::Input::QuadHit hit = HitOfGaze(head, gaze, screen);
  if (!screen.visible || !hit.on_plane)
    return std::nullopt;
  return std::array<float, 2>{hit.u, hit.v};
}

bool LooksAtSecondScreen(const Posef& head, const std::array<float, 2>& gaze,
                         const PanelQuad& second)
{
  const FrameXr::Input::QuadHit hit = HitOfGaze(head, gaze, second);
  return second.visible && FrameXr::GazeDimmer::WithinLookMargin(hit.on_plane, hit.u, hit.v);
}

SecondPlace DetachSecondScreen(const ScreenAnchor& anchor, const PanelQuad& second)
{
  const Vec3f from_player = second.pose.position - anchor.position;
  const float distance = std::max(FrameXr::Input::Length(from_player), 0.01f);
  SecondPlace place;
  place.on_its_own = true;
  place.distance =
      std::clamp(distance, ScreenPlacement::MIN_DISTANCE, ScreenPlacement::MAX_DISTANCE);
  const float yaw =
      (std::atan2(-from_player.x, -from_player.z) - anchor.yaw) * DEGREES;
  place.yaw_deg = std::remainder(yaw, 360.0f);
  place.pitch_deg = std::clamp(std::asin(std::clamp(from_player.y / distance, -1.0f, 1.0f)) * DEGREES,
                               -ScreenPlacement::MAX_PITCH_DEG, ScreenPlacement::MAX_PITCH_DEG);
  place.scale = Rig::ClampSecondScale(second.height_m / Rig::kBottomHeight);
  return place;
}

ScreenPlacement ToScreenPlacement(const SecondPlace& place)
{
  ScreenPlacement placement;
  placement.distance = place.distance;
  placement.yaw_deg = place.yaw_deg;
  placement.pitch_deg = place.pitch_deg;
  return placement;
}

SecondPlace WithScreenPlacement(SecondPlace place, const ScreenPlacement& placement)
{
  place.distance = placement.distance;
  place.yaw_deg = placement.yaw_deg;
  place.pitch_deg = placement.pitch_deg;
  return place;
}
}  // namespace VR::UI
