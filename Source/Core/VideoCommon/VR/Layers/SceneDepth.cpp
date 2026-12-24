// SPDX-FileCopyrightText: 2026 Boto VR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "VideoCommon/VR/Layers/SceneDepth.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace VR::Layers
{
namespace
{
// A camera with few draws isn't a scene, and a scene isn't given up for a frame or two of something
// else (a fade, a loading screen).
constexpr u32 MIN_DRAWS = 6;
constexpr u32 LOOKS_TO_LEAVE = 5;
// The action is where the nearest pieces cover this much of the picture together: the ground does,
// a character, a sign or a speech bubble doesn't, so they can come and go.
constexpr float ACTION_COVER = 0.15f;
constexpr std::size_t COVER_COLUMNS = 16;
constexpr std::size_t COVER_ROWS = 12;
// It is somewhere else once it has been for so many looks (half a second), and by more than this
// part of the scene.
constexpr u32 LOOKS_TO_MOVE = 8;
constexpr float SAME_PLACE = 0.02f;
// A new scene is taken as it is for so many looks: the first may have seen a part of a frame.
constexpr u32 LOOKS_TO_SETTLE = 3;
constexpr float EASE_SECONDS = 0.7f;
// Half the vertical field of view of a normal lens (40 degrees), as a tangent.
constexpr float NORMAL_LENS = 0.36397f;
// A 2D game's lens is under 5 degrees (Return to Dream Land's is 0.8). A map seen from afar (New
// Super Mario Bros. Wii's: 16 degrees) or a scope has a perspective of its own.
constexpr float LONG_LENS = 0.04366f;
// The Layer Separation that stands where that lens does: twice as much is twice as near.
constexpr float NORMAL_SEPARATION = 3.0f;
// The shift the scene's far end may have at most.
constexpr float MAX_FAR = 0.7f;

float WeightedQuantile(std::vector<std::pair<float, float>>* values, float quantile)
{
  std::ranges::sort(*values);
  float total = 0.0f;
  for (const auto& [value, weight] : *values)
    total += weight;
  float sum = 0.0f;
  for (const auto& [value, weight] : *values)
  {
    sum += weight;
    if (sum >= total * quantile)
      return value;
  }
  return values->back().first;
}
}  // namespace

float SceneProjection::HalfTangent() const
{
  return perspective && raw[2] != 0.0f ? 1.0f / std::fabs(raw[2]) : 0.0f;
}

bool SceneProjection::IsSameCamera(const SceneProjection& other) const
{
  const auto near_to = [](float a, float b) { return std::fabs(a - b) <= 0.15f * std::fabs(b); };
  return perspective == other.perspective && near_to(raw[0], other.raw[0]) &&
         near_to(raw[2], other.raw[2]);
}

void SceneDepth::Reset()
{
  *this = {};
}

void SceneDepth::Restart()
{
  m_group_count = 0;
  m_draw = 0;
  m_looks = 0;
}

bool SceneDepth::WantsMeasure() const
{
  return (m_draw + m_frame) % TURNS == 0;
}

void SceneDepth::AddDraw(const SceneDraw& draw, bool measured, float near_depth, float far_depth,
                         const SceneRect& rect)
{
  ++m_draw;
  if (draw.effect || !draw.depth_test || draw.projection.raw[2] == 0.0f)
    return;
  if (m_active && draw.projection.IsSameCamera(m_main))
    m_main_seen = true;

  Group* group = nullptr;
  for (std::size_t i = 0; i < m_group_count; ++i)
  {
    if (m_groups[i].projection.IsSameCamera(draw.projection))
      group = &m_groups[i];
  }
  if (!group)
  {
    if (m_group_count == MAX_GROUPS)
      return;
    if (m_groups.size() == m_group_count)
      m_groups.emplace_back();
    group = &m_groups[m_group_count++];
    group->projection = draw.projection;
    group->draws = 0;
    group->nearest = 0.0f;
    group->samples.clear();
  }
  group->projection = draw.projection;
  ++group->draws;
  if (!measured || !std::isfinite(near_depth) || !std::isfinite(far_depth) ||
      !(rect.right > rect.left) || !(rect.bottom > rect.top))
  {
    return;
  }
  group->nearest = group->samples.empty() ? near_depth : std::min(group->nearest, near_depth);
  group->samples.push_back({0.5f * (near_depth + far_depth), rect});
}

void SceneDepth::EndFrame(float seconds, float separation)
{
  m_draw = 0;
  m_main_seen = false;
  m_seconds += seconds;
  if (separation <= 0.0f)
  {
    if (m_active || m_group_count != 0)
      Reset();
    return;
  }
  if (++m_frame % TURNS == 0)
    Look(std::exchange(m_seconds, 0.0f), separation);
}

float SceneDepth::FindAction(std::vector<Sample>* samples)
{
  std::ranges::sort(*samples, {}, &Sample::depth);
  // How much of each cell of the picture is covered so far: what overlaps counts once.
  std::array<float, COVER_COLUMNS * COVER_ROWS> cells{};
  float covered = 0.0f;
  for (const auto& [depth, rect] : *samples)
  {
    const float left = std::clamp(rect.left, 0.0f, 1.0f) * COVER_COLUMNS;
    const float right = std::clamp(rect.right, 0.0f, 1.0f) * COVER_COLUMNS;
    const float top = std::clamp(rect.top, 0.0f, 1.0f) * COVER_ROWS;
    const float bottom = std::clamp(rect.bottom, 0.0f, 1.0f) * COVER_ROWS;
    for (auto y = static_cast<std::size_t>(top); y < COVER_ROWS && y < bottom; ++y)
    {
      const float height = std::min(bottom, y + 1.0f) - std::max(top, y + 0.0f);
      for (auto x = static_cast<std::size_t>(left); x < COVER_COLUMNS && x < right; ++x)
      {
        const float width = std::min(right, x + 1.0f) - std::max(left, x + 0.0f);
        float& cell = cells[y * COVER_COLUMNS + x];
        const float cover = std::max(cell, width * height);
        covered += cover - cell;
        cell = cover;
      }
    }
    if (covered >= ACTION_COVER * cells.size())
      return depth;
  }
  return samples->back().depth;
}

void SceneDepth::Look(float seconds, float separation)
{
  const std::size_t count = std::exchange(m_group_count, 0);

  Group* main = nullptr;
  for (std::size_t i = 0; i < count; ++i)
  {
    if (m_groups[i].draws >= MIN_DRAWS * TURNS && (!main || m_groups[i].draws > main->draws))
      main = &m_groups[i];
  }
  // A game with a real camera keeps its own depth, however many pieces its HUD has. A few draws
  // through such a camera are a 2D game's backdrop.
  bool flat = main && main->projection.HalfTangent() < LONG_LENS;
  for (std::size_t i = 0; flat && i < count; ++i)
  {
    flat = m_groups[i].projection.HalfTangent() < LONG_LENS || m_groups[i].draws * 4 < main->draws;
  }
  if (!flat || main->samples.empty())
  {
    if (!flat && ++m_looks_other >= LOOKS_TO_LEAVE)
    {
      m_active = false;
      m_looks = 0;
    }
    return;
  }

  std::vector<std::pair<float, float>> all;
  for (const Sample& sample : main->samples)
  {
    const SceneRect& rect = sample.rect;
    all.emplace_back(sample.depth, std::sqrt((rect.right - rect.left) * (rect.bottom - rect.top)));
  }
  const float end = WeightedQuantile(&all, 0.98f);
  float middle = std::min(FindAction(&main->samples), end);

  if (!main->projection.IsSameCamera(m_main))
    m_looks = 0;
  const bool settled = m_looks >= LOOKS_TO_SETTLE;
  m_looks += settled ? 0 : 1;
  // A fade over the picture, or a look that missed the ground, doesn't move the screen.
  if (settled && std::fabs(middle - m_target) > SAME_PLACE * (end - main->samples.front().depth) &&
      ++m_looks_moved < LOOKS_TO_MOVE)
  {
    middle = m_target;
  }
  else
  {
    m_target = middle;
    m_looks_moved = 0;
  }

  // Half the picture's height at the action, and how far away a normal lens shows that much.
  const float half_height = main->projection.perspective ?
                                std::fabs(middle) * main->projection.HalfTangent() :
                                1.0f / std::fabs(main->projection.raw[2]);
  const float fitting =
      std::max({half_height / NORMAL_LENS, (end - middle) * (1.0f - MAX_FAR) / MAX_FAR, 1.0e-3f});
  const float distance = fitting * NORMAL_SEPARATION / separation;

  const bool same = settled && std::fabs(middle - m_action) < 2.0f * distance;
  const float ease = same ? 1.0f - std::exp(-std::max(seconds, 0.0f) / EASE_SECONDS) : 1.0f;
  m_action += (middle - m_action) * ease;
  m_far += (end - m_far) * ease;
  m_distance += (distance - m_distance) * ease;
  m_main = main->projection;
  m_active = true;
  m_looks_other = 0;

  // The nearest thing of the cameras that draw a backdrop: it goes on from where the scene ends.
  float nearest = 0.0f;
  for (const Group* group = m_groups.data(); group != main; ++group)
  {
    if (group->projection.perspective && !group->samples.empty() && group->nearest > 0.0f)
      nearest = nearest == 0.0f ? group->nearest : std::min(nearest, group->nearest);
  }
  if (nearest > 0.0f)
    m_backdrop_near = same && m_backdrop_near > 0.0f ?
                          m_backdrop_near + (nearest - m_backdrop_near) * ease :
                          nearest;
}

SceneDepthParams SceneDepth::Place(const SceneDraw& draw, float z_scale, float z_offset,
                                   float hud) const
{
  const float screen = m_distance;
  if (!draw.effect && draw.depth_test)
  {
    const float base = m_distance - m_action;
    if (draw.projection.IsSameCamera(m_main))
    {
      if (draw.projection.perspective)
        return {0.0f, 1.0f, base, screen};
      const float p4 = draw.projection.raw[4];
      const float p5 = draw.projection.raw[5];
      if (p4 != 0.0f && z_scale != 0.0f)
      {
        // clip z = p4 * view z + p5 = (w * z_offset - z) / z_scale, and w is 1.
        return {1.0f / (z_scale * p4), 0.0f, (p5 - z_offset / z_scale) / p4 + base, screen};
      }
    }
    else if (draw.projection.perspective && !m_main_seen && m_backdrop_near > 0.0f)
    {
      const float scene_end = SceneShift(std::max(m_far + base, screen), screen);
      return {0.0f, 1.0f, 0.0f, (1.0f - scene_end) * m_backdrop_near};
    }
  }
  if (draw.effect)
    hud = 0.0f;
  return {0.0f, 0.0f, hud, 0.0f};
}
}  // namespace VR::Layers
