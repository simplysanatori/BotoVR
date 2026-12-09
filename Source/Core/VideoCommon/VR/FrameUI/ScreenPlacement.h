// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "Core/Config/GraphicsSettings.h"

#include "VideoCommon/VR/FrameUI/geometry.h"

// Where the virtual screen is: a distance and a direction from where the player's head was when
// the view was last recentred, always facing that point. A grip carries it round (Azahar for
// Frame's free grab), that hand's stick sets its distance and size. No OpenXR here (unit tested).
namespace VR::UI
{
struct ScreenPlacement
{
  static constexpr float MIN_DISTANCE = 0.5f;
  static constexpr float MAX_DISTANCE = 10.0f;
  static constexpr float MIN_HEIGHT = 0.5f;
  static constexpr float MAX_HEIGHT = 5.0f;
  static constexpr float MAX_PITCH_DEG = 75.0f;

  float distance = 2.0f;
  float height = 1.5f;
  // Degrees from straight ahead of the anchor: positive is left, and up.
  float yaw_deg = 0.0f;
  float pitch_deg = 0.0f;

  bool operator==(const ScreenPlacement&) const = default;
};

// The player's head at the last recentre: its place and its heading (radians, positive left).
struct ScreenAnchor
{
  FrameXr::Input::Vec3f position;
  float yaw = 0.0f;
};

// The screen's pose: it faces +Z (towards the player) like a quad layer.
FrameXr::Input::Posef PlaceScreen(const ScreenAnchor& anchor, const ScreenPlacement& placement);

// The screen with a stick for `dt` seconds: up and down is further and nearer (1 m/s, more from
// further away), right and left is bigger and smaller.
ScreenPlacement MoveWithStick(ScreenPlacement placement, float stick_x, float stick_y, float dt);

// Natural 3D on a screen `width` metres wide for eyes `eye_distance` metres apart: how far each
// eye's picture moves at infinity, in NDC. With that and the projection's convergence c, a thing at
// depth w in the game is seen w / c screen distances away.
constexpr float NaturalShift(float eye_distance, float width)
{
  return eye_distance / width;
}

// Flat's Side by Side, with no headset: natural 3D for the headset's screen, `height` metres high
// (Screen Size) and `aspect` wide, seen with eyes `eye_distance` metres apart.
constexpr float FlatNaturalShift(float height, float aspect, float eye_distance)
{
  return height > 0.0f && aspect > 0.0f ? NaturalShift(eye_distance, height * aspect) : 0.0f;
}

// HUD Depth (Stereoscopic 3D): how far the right eye's 2D HUD moves right, in NDC (the left eye's
// the same to the left), for `hud_depth` in percent of the natural shift: above 0 it is farther
// than the screen, below 0 nearer. -50 to 50: at 50 it is twice as far as the screen, at -50 two
// thirds as far, and never past infinity.
constexpr float HudDepthShift(float hud_depth, float natural_shift)
{
  const float depth = hud_depth < -50.0f ? -50.0f : (hud_depth > 50.0f ? 50.0f : hud_depth);
  return natural_shift > 0.0f ? depth * 0.01f * natural_shift : 0.0f;
}

// What each eye's picture is moved by, in NDC (GeometryShaderGen's stereoparams x and y).
struct EyeShifts
{
  float left = 0.0f;
  float right = 0.0f;

  bool operator==(const EyeShifts&) const = default;
};

// Stereoscopic 3D, a game's 3D draw: at infinity each eye moves `depth` percent (3D Depth) of the
// natural shift, the left eye left unless `swap` (Swap Eyes); Window Parallax adds the head's move
// `window` (in those shifts) to both. 3D Depth Off moves neither: both eyes see the same picture.
constexpr EyeShifts ScreenEyeShifts(float depth, float natural_shift, float window, bool swap)
{
  if (Config::IsVRScreenDepthOff(depth))
    return {};
  const float offset = natural_shift * depth * 0.01f;
  const float head = window * offset;
  return {(swap ? offset : -offset) + head, (swap ? -offset : offset) + head};
}

// The same for the HUD's 2D draws with HUD Depth (HudDepthShift); none with 3D Depth Off.
constexpr EyeShifts HudEyeShifts(float depth, float hud_depth, float natural_shift, bool swap)
{
  if (Config::IsVRScreenDepthOff(depth))
    return {};
  const float shift = HudDepthShift(hud_depth, natural_shift);
  return {swap ? shift : -shift, swap ? -shift : shift};
}

// A grip holding the screen: it stays under the beam, at its distance.
class ScreenGrab
{
public:
  void Begin(const ScreenAnchor& anchor, const ScreenPlacement& placement,
             const FrameXr::Input::Ray& ray);
  ScreenPlacement Update(const ScreenAnchor& anchor, ScreenPlacement placement,
                         const FrameXr::Input::Ray& ray) const;
  // Round the anchor, under the beam as it is.
  ScreenPlacement Nudge(ScreenPlacement placement, float yaw_deg);

private:
  float m_yaw_offset = 0.0f;
  float m_pitch_offset = 0.0f;
};
}  // namespace VR::UI
