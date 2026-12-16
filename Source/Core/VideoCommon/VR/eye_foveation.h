// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>

// Eye-Tracked Foveation, from Azahar VR's foveation (video_core/renderer_vulkan/vk_foveation.h
// and vr_gaze.h): three rings around where the eyes look, each with its own detail. The gaze is a
// direction of the head; it becomes a point of each eye's picture through that eye's field of
// view. No Vulkan or OpenXR here (unit tested).
namespace VR::Foveation
{
// The ring rows' ranges: percent of half the picture (the rings are ellipses of the picture).
constexpr std::uint32_t MIN_INNER_PCT = 10;
constexpr std::uint32_t MAX_INNER_PCT = 80;
constexpr std::uint32_t MIN_MIDDLE_PCT = 20;
constexpr std::uint32_t MAX_MIDDLE_PCT = 100;
constexpr std::uint32_t RING_PCT_STEP = 5;
// The rates: 0 Full, 1 1/2, 2 1/4, 3 1/8, 4 1/16 of the pixels shaded.
constexpr std::uint32_t MAX_RATE = 4;

struct Rings
{
  std::uint32_t inner_pct = 40;
  std::uint32_t middle_pct = 70;
  std::uint32_t middle_rate = 2;
  std::uint32_t outer_rate = 4;
  bool operator==(const Rings&) const = default;
};

// The rings of Foveated Rendering's Low, Medium and High (Azahar VR's). Nothing for Off.
constexpr std::optional<Rings> PresetRings(int level)
{
  switch (level)
  {
  case 1:
    return Rings{55, 85, 1, 2};
  case 2:
    return Rings{40, 70, 2, 4};
  case 3:
    return Rings{20, 45, 2, 4};
  default:
    return std::nullopt;
  }
}

// Full detail everywhere: Foveated Rendering was turned off during the game.
constexpr Rings FULL_DETAIL{MAX_INNER_PCT, MAX_MIDDLE_PCT, 0, 0};

constexpr Rings ClampRings(int inner_pct, int middle_pct, int middle_rate, int outer_rate)
{
  const auto in = [](int value, std::uint32_t low, std::uint32_t high) {
    return static_cast<std::uint32_t>(
        std::clamp(value, static_cast<int>(low), static_cast<int>(high)));
  };
  return {in(inner_pct, MIN_INNER_PCT, MAX_INNER_PCT),
          in(middle_pct, MIN_MIDDLE_PCT, MAX_MIDDLE_PCT), in(middle_rate, 0, MAX_RATE),
          in(outer_rate, 0, MAX_RATE)};
}

// A texel of a shading rate image (VK_KHR_fragment_shading_rate): log2(width) << 2 | log2(height)
// of the fragment, for a rate: 1x1, 1x2, 2x2, 2x4, 4x4.
constexpr std::uint8_t RateByte(std::uint32_t rate)
{
  constexpr std::array<std::uint8_t, 5> BYTES = {0, (0 << 2) | 1, (1 << 2) | 1, (1 << 2) | 2,
                                                 (2 << 2) | 2};
  return BYTES[std::min(rate, MAX_RATE)];
}

// The rate `d` from the centre, in halves of the picture (an ellipse distance).
inline std::uint8_t RateForDistance(const Rings& rings, float d)
{
  const float inner = static_cast<float>(rings.inner_pct) * 0.01f;
  const float middle = std::max(inner, static_cast<float>(rings.middle_pct) * 0.01f);
  if (d <= inner)
    return RateByte(0);
  return RateByte(d <= middle ? rings.middle_rate : rings.outer_rate);
}

// One eye's layer of a shading rate image of `width` x `height` texels of `texel_w` x `texel_h`
// pixels. The rings are ellipses of the picture `region` (left, top, width, height, in pixels),
// centred on (centre_u, centre_v) of that picture (0 to 1 from its left and top).
inline void FillRateLayer(std::uint8_t* dst, std::uint32_t width, std::uint32_t height,
                          std::uint32_t texel_w, std::uint32_t texel_h,
                          const std::array<float, 4>& region, float centre_u, float centre_v,
                          const Rings& rings)
{
  const float region_w = std::max(region[2], 1.0f);
  const float region_h = std::max(region[3], 1.0f);
  for (std::uint32_t y = 0; y < height; ++y)
  {
    const float py = (static_cast<float>(y) + 0.5f) * static_cast<float>(texel_h);
    const float dy = ((py - region[1]) / region_h - centre_v) * 2.0f;
    for (std::uint32_t x = 0; x < width; ++x)
    {
      const float px = (static_cast<float>(x) + 0.5f) * static_cast<float>(texel_w);
      const float dx = ((px - region[0]) / region_w - centre_u) * 2.0f;
      dst[static_cast<std::size_t>(y) * width + x] =
          RateForDistance(rings, std::sqrt(dx * dx + dy * dy));
    }
  }
}

struct Quat
{
  float x = 0.f, y = 0.f, z = 0.f, w = 1.f;
};

// v rotated by q, or by its inverse. q must be of unit length.
inline std::array<float, 3> Rotate(const Quat& q, const std::array<float, 3>& v, bool inverse)
{
  const float qx = inverse ? -q.x : q.x;
  const float qy = inverse ? -q.y : q.y;
  const float qz = inverse ? -q.z : q.z;
  const float tx = 2.f * (qy * v[2] - qz * v[1]);
  const float ty = 2.f * (qz * v[0] - qx * v[2]);
  const float tz = 2.f * (qx * v[1] - qy * v[0]);
  return {v[0] + q.w * tx + (qy * tz - qz * ty), v[1] + q.w * ty + (qz * tx - qx * tz),
          v[2] + q.w * tz + (qx * ty - qy * tx)};
}

inline std::optional<Quat> Normalized(const Quat& q)
{
  const float length = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
  if (!(length > 0.5f) || !std::isfinite(length))
    return std::nullopt;
  return Quat{q.x / length, q.y / length, q.z / length, q.w / length};
}

// A direction (OpenXR: -Z forward, +Y up) as its tangents across (+ right) and up (+ up). Nothing
// for a direction more than ~70 degrees off forward.
inline std::optional<std::array<float, 2>> TangentsOf(const std::array<float, 3>& dir)
{
  const float length = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
  if (!(-dir[2] > 0.34f * length))
    return std::nullopt;
  return std::array<float, 2>{dir[0] / -dir[2], dir[1] / -dir[2]};
}

// Where the gaze pose looks (its orientation in the head's space), as tangents of the head.
inline std::optional<std::array<float, 2>> GazeTangents(const Quat& gaze)
{
  const auto q = Normalized(gaze);
  if (!q)
    return std::nullopt;
  return TangentsOf(Rotate(*q, {0.f, 0.f, -1.f}, false));
}

// The head's gaze tangents as an eye sees them; `eye` is the eye's orientation in the head's
// space (a headset's eyes may be turned out a little from the head's forward).
inline std::optional<std::array<float, 2>> InEye(const std::array<float, 2>& head_tangents,
                                                 const Quat& eye)
{
  const auto q = Normalized(eye);
  if (!q)
    return std::nullopt;
  return TangentsOf(Rotate(*q, {head_tangents[0], head_tangents[1], -1.f}, true));
}

// An eye's field of view as tangents: left (negative), right, up, down (negative).
using Fov = std::array<float, 4>;

// Where tangents of an eye fall in its picture, 0 to 1 from the left and from the top, kept
// within the picture.
inline std::array<float, 2> PicturePoint(const Fov& fov, const std::array<float, 2>& tangents)
{
  const float width = std::max(fov[1] - fov[0], 1e-3f);
  const float height = std::max(fov[2] - fov[3], 1e-3f);
  return {std::clamp((tangents[0] - fov[0]) / width, 0.0f, 1.0f),
          std::clamp((fov[2] - tangents[1]) / height, 0.0f, 1.0f)};
}

// The gaze from frame to frame: smoothed a little (half the old and half the new, as Azahar VR
// does) so a saccade does not show coarse pixels where the eyes land, and held through a blink
// (up to HOLD_NS without a valid sample) before it is let go.
class GazeFilter
{
public:
  static constexpr std::int64_t HOLD_NS = 250'000'000;

  std::optional<std::array<float, 2>> Update(const std::optional<std::array<float, 2>>& sample,
                                             std::int64_t now_ns)
  {
    if (sample && std::isfinite((*sample)[0]) && std::isfinite((*sample)[1]))
    {
      if (m_value && now_ns - m_last_valid_ns <= HOLD_NS)
      {
        m_value = std::array<float, 2>{0.5f * ((*m_value)[0] + (*sample)[0]),
                                       0.5f * ((*m_value)[1] + (*sample)[1])};
      }
      else
      {
        m_value = sample;
      }
      m_last_valid_ns = now_ns;
    }
    else if (m_value && now_ns - m_last_valid_ns > HOLD_NS)
    {
      m_value.reset();
    }
    return m_value;
  }

  void Reset() { m_value.reset(); }

private:
  std::optional<std::array<float, 2>> m_value;
  std::int64_t m_last_valid_ns = 0;
};
}  // namespace VR::Foveation
