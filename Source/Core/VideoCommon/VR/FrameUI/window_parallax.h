// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.

#pragma once

#include <algorithm>
#include <cmath>

#include "VideoCommon/VR/FrameUI/types.h"

// Window Parallax (Stereoscopic 3D), from Azahar VR's HoloFollow (video_core/vr_depth_shift.h):
// the head's sideways move against the screen is added to both eyes' 3D shift, so the screen acts
// like a window. With the shift at w - convergence, things at the screen stay, far ones slide with
// the head and near ones against it. The rest point follows the head slowly, so sitting off
// centre leaves no lasting shift; the result is clamped to one eye's shift. Azahar steps it at
// each refresh of the headset; here it is stepped at each game frame, so the rates are per second.
// No OpenXR here (unit tested).
namespace VR::UI
{
class WindowParallax
{
public:
  // How fast the rest follows the head and the value follows its target, per second. Azahar's
  // 0.006 and 0.35 per refresh at 90 Hz.
  static constexpr float REST_RATE = 0.5417f;
  static constexpr float VALUE_RATE = 38.77f;
  // The longest step: a frame after a pause does not jump.
  static constexpr float MAX_DT = 0.1f;

  // `dx_m`: the head's sideways place against the screen (HeadAcross), `half_ipd_m` half the
  // distance between the eyes, `dt` seconds since the last step. -1 to 1: the head's move from
  // its rest in half eye distances, which times one eye's shift is the window's shift.
  float Step(float dx_m, float half_ipd_m, float dt)
  {
    if (!std::isfinite(dx_m))
      return m_value;
    if (!m_started)
    {
      m_rest = dx_m;
      m_started = true;
    }
    dt = std::isfinite(dt) ? std::clamp(dt, 0.0f, MAX_DT) : 0.0f;
    m_rest += (dx_m - m_rest) * (1.0f - std::exp(-REST_RATE * dt));
    const float raw = half_ipd_m > 0.001f ? (dx_m - m_rest) / half_ipd_m : 0.0f;
    m_value += (std::clamp(raw, -1.0f, 1.0f) - m_value) * (1.0f - std::exp(-VALUE_RATE * dt));
    return m_value;
  }

  void Reset()
  {
    m_started = false;
    m_rest = 0.0f;
    m_value = 0.0f;
  }

  float Value() const { return m_value; }

private:
  float m_rest = 0.0f;
  float m_value = 0.0f;
  bool m_started = false;
};

// How far the head is to the right of the screen's middle, along the screen's own right axis
// (a quad layer faces +Z, so its right is +X), in metres.
inline float HeadAcross(const FrameXr::Input::Vec3f& head, const FrameXr::Input::Posef& screen)
{
  const FrameXr::Input::Quatf& o = screen.orientation;
  const float rx = 1.0f - 2.0f * (o.y * o.y + o.z * o.z);
  const float ry = 2.0f * (o.x * o.y + o.w * o.z);
  const float rz = 2.0f * (o.x * o.z - o.w * o.y);
  const FrameXr::Input::Vec3f& c = screen.position;
  return (head.x - c.x) * rx + (head.y - c.y) * ry + (head.z - c.z) * rz;
}
}  // namespace VR::UI
