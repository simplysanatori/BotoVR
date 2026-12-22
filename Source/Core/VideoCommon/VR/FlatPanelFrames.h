// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// Frames that an Immersive session shows on a panel, at the virtual screen's place: the ones a game
// composes in RAM, which have no eye images (from DolphinVR Redux), and the ones it zooms in for, as
// through a rifle's scope. The headset's own field of view takes the place of the game's, so there is
// no zoom around the player.

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>

#include "Common/CommonTypes.h"

namespace VR
{
// Whether the game's camera is zoomed in: the field of view of most of the frame's perspective
// draws against the one the game usually has. Video thread.
class SceneZoom
{
public:
  // Vertical, as the projection's scale: 1 / tan(half the field of view).
  void AddDraw(float scale)
  {
    if (std::isfinite(scale) && scale > MIN_SCALE && scale < MAX_SCALE)
      ++m_draws[static_cast<size_t>(std::log2(scale / MIN_SCALE) * STEPS_PER_DOUBLE)];
  }

  // The frame's draws are complete.
  bool EndFrame()
  {
    const float scale = GetMedian();
    m_draws = {};
    if (scale <= 0.0f)  // a menu, a video
      return m_zoomed;
    if (m_usual <= 0.0f)
      m_usual = scale;

    const bool zoomed = scale >= MIN_ZOOMED_SCALE &&
                        scale >= m_usual * (m_zoomed ? ZOOM_OUT_RATIO : ZOOM_IN_RATIO);
    m_run = zoomed != m_zoomed ? m_run + 1 : 0;
    if (m_run >= RUN_FRAMES)
    {
      m_zoomed = zoomed;
      m_run = 0;
      m_zoomed_frames = 0;
    }
    if (!m_zoomed)
    {
      m_usual += (scale - m_usual) * FOLLOW;
    }
    else if (++m_zoomed_frames >= LONGEST_ZOOM_FRAMES)
    {
      // Too long for a zoom: the game's camera is this one now.
      m_usual = scale;
      m_zoomed = false;
    }
    return m_zoomed;
  }

  bool IsZoomed() const { return m_zoomed; }
  void Reset() { *this = {}; }

private:
  static constexpr float MIN_SCALE = 0.25f, MAX_SCALE = 64.0f;
  static constexpr float STEPS_PER_DOUBLE = 8.0f;
  // 1.7 times nearer than usual, and no more than about 39 degrees high: a game's own changes
  // (a sprint, a boost, a camera in a corridor) are smaller.
  static constexpr float ZOOM_IN_RATIO = 1.7f, ZOOM_OUT_RATIO = 1.4f, MIN_ZOOMED_SCALE = 2.8f;
  static constexpr float FOLLOW = 0.005f;
  static constexpr u32 RUN_FRAMES = 3;
  static constexpr u32 LONGEST_ZOOM_FRAMES = 3600;

  float GetMedian() const
  {
    const u32 total = std::accumulate(m_draws.begin(), m_draws.end(), 0u);
    u32 seen = 0;
    for (size_t i = 0; i < m_draws.size(); ++i)
    {
      seen += m_draws[i];
      if (total != 0 && seen * 2 >= total)
        return MIN_SCALE * std::exp2((static_cast<float>(i) + 0.5f) / STEPS_PER_DOUBLE);
    }
    return 0.0f;
  }

  std::array<u32, 65> m_draws{};
  float m_usual = 0.0f;
  u32 m_run = 0;
  u32 m_zoomed_frames = 0;
  bool m_zoomed = false;
};

// Which frames go on the panel, and which are drawn for it (VR::SetVRNativeFrames). Those drawn
// while it changes are half of one kind, so the panel comes and goes a frame or two later.
class FlatPanelFrames
{
public:
  // A new frame of the game: whether it has both eyes' images, and whether the game is zoomed in.
  void OnFrame(bool two_layers, bool zoomed)
  {
    const bool wanted = !two_layers || zoomed;
    if (m_panel)
    {
      m_native = wanted;
      m_exit = wanted ? 0 : m_exit + 1;
      if (m_exit > EXIT_FRAMES)
        *this = {};
      return;
    }
    if (two_layers)
      m_mono_needed = MONO_FRAMES;
    m_run = wanted ? m_run + 1 : 0;
    m_panel = m_run >= (two_layers ? ZOOMED_FRAMES : m_mono_needed);
    m_native = m_panel || zoomed;
  }

  // The frames a state load rebuilds from RAM have one layer: not on the panel for those.
  void OnStateLoaded()
  {
    *this = {};
    m_mono_needed = MONO_FRAMES_AFTER_LOAD;
  }

  bool IsOnPanel() const { return m_panel; }
  bool IsDrawnNatively() const { return m_native; }

private:
  static constexpr u32 MONO_FRAMES = 2, MONO_FRAMES_AFTER_LOAD = 10;
  static constexpr u32 ZOOMED_FRAMES = 2;
  static constexpr u32 EXIT_FRAMES = 2;

  u32 m_mono_needed = MONO_FRAMES;
  u32 m_run = 0;
  u32 m_exit = 0;
  bool m_panel = false;
  bool m_native = false;
};
}  // namespace VR
