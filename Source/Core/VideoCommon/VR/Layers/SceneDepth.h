// SPDX-FileCopyrightText: 2026 Boto VR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Depth for 2D games in Stereoscopic 3D. A side-scroller is drawn without perspective (Epic Yarn,
// New Super Mario Bros. Wii) or from hundreds of units away through a lens of a degree or so
// (Return to Dream Land): Dolphin's stereo then moves the whole scene by one amount, or not at all.
// The scene still has its depth, in the vertices. SceneDepth finds the frame's main projection and
// the depth the action is at, and places every draw as if the camera stood as near as a normal lens
// needs to show the same picture. Many games number their layers with no regard to the picture's
// scale, so the camera stands far enough back for its far end to be at MAX_FAR.
//
// The shader takes d = z * coeff_z + w * coeff_w + base (z and w of the vertex in clip space) and
// moves the vertex by the eye's shift times SceneShift(d, screen): 0 at the screen, 1 at infinity.
//
// Pure, no Dolphin state: unit tested. Video thread.

#pragma once

#include <array>
#include <cstddef>
#include <vector>

#include "Common/CommonTypes.h"

namespace VR::Layers
{
// What nothing in front of the screen reaches, in shifts: about a third of the way to the player.
constexpr float MIN_SHIFT = -0.5f;

// The shift of a thing at depth d, as GeometryShaderGen's scene_depth has it. Behind the screen, as
// a camera sees it; in front it eases towards MIN_SHIFT, so the layers there keep their order.
constexpr float SceneShift(float d, float screen)
{
  if (screen <= 0.0f)
    return d;
  const float in_front = 1.0f - d / screen;
  return in_front > 0.0f ? -in_front / (1.0f - in_front / MIN_SHIFT) : 1.0f - screen / d;
}

// A projection matrix as the game loads it (xfmem.projection).
struct SceneProjection
{
  std::array<float, 6> raw{};
  bool perspective = false;

  // Tangent of half the vertical field of view; 0 without perspective.
  float HalfTangent() const;
  // The same camera: its picture may pan and zoom a little from frame to frame.
  bool IsSameCamera(const SceneProjection& other) const;
};

// The part of the picture a draw covers, 0..1 from its top left corner.
struct SceneRect
{
  float left = 0.0f;
  float top = 0.0f;
  float right = 0.0f;
  float bottom = 0.0f;
};

struct SceneDraw
{
  SceneProjection projection;
  bool depth_test = false;
  // Drawn into a texture, or a picture the game copied from its frame drawn back over all of it.
  bool effect = false;
};

// What GeometryShaderGen's scene_depth reads (cvr_depth).
struct SceneDepthParams
{
  float coeff_z = 0.0f;
  float coeff_w = 0.0f;
  float base = 0.0f;
  float screen = 0.0f;  // 0: d is the shift

  bool operator==(const SceneDepthParams&) const = default;
};

class SceneDepth
{
public:
  // Each draw is measured once in this many frames, and the scene is looked at once in as many.
  static constexpr u32 TURNS = 4;

  void Reset();
  // Something else may be on the picture from here on (a state was loaded): no easing into it.
  void Restart();

  // Whether the next draw is one to measure: all of them would cost too much, so they take turns.
  bool WantsMeasure() const;
  // A draw of this frame, in order. `depth` is its middle's distance from the camera along the view
  // (-z in view space), `rect` the part of the picture it covers; only with `measured`.
  void AddDraw(const SceneDraw& draw, bool measured, float near_depth, float far_depth,
               const SceneRect& rect);
  // The frame is done. `separation`: Layer Separation, 0 (off) to 6.
  void EndFrame(float seconds, float separation);

  // The last frames were a 2D game's scene.
  bool IsActive() const { return m_active; }
  // Where the draw goes: the action is at the screen. (Convergence is not for this: games' own
  // values are in their units, New Super Mario Bros. Wii's is 2211 for its map.) `z_scale` and
  // `z_offset`: the vertex shader's depth range (z = w * z_offset - clip z * z_scale). `hud` is
  // where the 2D HUD sits, in shifts (0 the screen).
  SceneDepthParams Place(const SceneDraw& draw, float z_scale, float z_offset, float hud) const;

private:
  void Look(float seconds, float separation);

  struct Sample
  {
    float depth;
    SceneRect rect;
  };
  static float FindAction(std::vector<Sample>* samples);
  struct Group
  {
    SceneProjection projection;
    u32 draws = 0;
    float nearest = 0.0f;
    std::vector<Sample> samples;
  };
  static constexpr std::size_t MAX_GROUPS = 12;

  std::vector<Group> m_groups;
  std::size_t m_group_count = 0;
  u32 m_draw = 0;
  u32 m_frame = 0;
  float m_seconds = 0.0f;

  bool m_active = false;
  SceneProjection m_main;
  // Where the action was last seen to be, and for how many looks it has been somewhere else.
  float m_target = 0.0f;
  u32 m_looks_moved = 0;
  // Looks at this scene so far, up to LOOKS_TO_SETTLE.
  u32 m_looks = 0;
  // The depth of the action and the far end of the scene, and the camera's distance, all eased.
  float m_action = 0.0f;
  float m_far = 0.0f;
  float m_distance = 1.0f;
  float m_backdrop_near = 0.0f;
  // This frame's main camera has drawn: another camera's draw before it is the backdrop.
  bool m_main_seen = false;
  u32 m_looks_other = 0;
};
}  // namespace VR::Layers
