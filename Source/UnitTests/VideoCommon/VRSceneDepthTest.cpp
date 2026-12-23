// SPDX-FileCopyrightText: 2026 Boto VR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include <gtest/gtest.h>

#include <algorithm>

#include "VideoCommon/VR/Layers/SceneDepth.h"

using namespace VR::Layers;

namespace
{
constexpr float SEPARATION = 3.0f;
constexpr float FRAME = 1.0f / 60.0f;

// A picture 608 x 456 units, depth 0..1000 from the camera.
SceneDraw Ortho()
{
  return {{{1.0f / 304.0f, 0.0f, 1.0f / 228.0f, 0.0f, -0.001f, -1.0f}, false}, true, false};
}

SceneDraw Lens(float half_tangent)
{
  return {
      {{0.75f / half_tangent, 0.0f, 1.0f / half_tangent, 0.0f, -0.01f, -1.0f}, true}, true, false};
}

// One layer: `count` draws at one depth.
void Layer(SceneDepth* scene, const SceneDraw& draw, float depth, float area, int count = 8)
{
  for (int i = 0; i < count; ++i)
    scene->AddDraw(draw, scene->WantsMeasure(), depth, depth, area);
}

float Shift(const SceneDepthParams& p, float z, float w)
{
  return SceneShift(z * p.coeff_z + w * p.coeff_w + p.base, p.screen);
}

// The vertex shader's z of an orthographic vertex this far from the camera.
float OrthoZ(const SceneDraw& draw, float depth, float scale, float offset)
{
  return offset - (draw.projection.raw[4] * -depth + draw.projection.raw[5]) * scale;
}

// The frames in which every draw is measured.
template <typename F>
void Look(SceneDepth* scene, F&& frame, float separation = SEPARATION)
{
  for (u32 i = 0; i < SceneDepth::TURNS; ++i)
  {
    frame();
    scene->EndFrame(FRAME, separation);
  }
}

void SideScroller(SceneDepth* scene)
{
  Layer(scene, Ortho(), 900.0f, 1.0f, 4);
  Layer(scene, Ortho(), 700.0f, 0.2f);
  Layer(scene, Ortho(), 500.0f, 0.05f, 40);
  Layer(scene, Ortho(), 400.0f, 0.1f, 4);
}
}  // namespace

TEST(VRSceneDepth, OrthographicLayersKeepTheirOrder)
{
  SceneDepth scene;
  EXPECT_FALSE(scene.IsActive());
  Look(&scene, [&] { SideScroller(&scene); });
  ASSERT_TRUE(scene.IsActive());

  // Both ways a backend can map the depth.
  for (const auto& [scale, offset] : {std::pair{1.0f, 0.0f}, std::pair{0.5f, 0.25f}})
  {
    const SceneDepthParams p = scene.Place(Ortho(), scale, offset, 0.0f);
    const auto at = [&](float depth) {
      return Shift(p, OrthoZ(Ortho(), depth, scale, offset), 1.0f);
    };
    EXPECT_NEAR(at(500.0f), 0.0f, 1.0e-3f);
    EXPECT_LT(at(300.0f), -0.1f);
    EXPECT_GT(at(700.0f), 0.1f);
    EXPECT_GT(at(900.0f), at(700.0f));
    EXPECT_LE(at(100000.0f), 1.0f);
    EXPECT_GE(at(0.0f), MIN_SHIFT);
  }
}

TEST(VRSceneDepth, ANormalLensAtTheSameSizeHasTheSameShift)
{
  SceneDepth scene;
  Look(&scene, [&] { SideScroller(&scene); });
  // 228 units in half a picture through 20 degrees: 626 units away. 200 units further back.
  const SceneDepthParams p = scene.Place(Ortho(), 1.0f, 0.0f, 0.0f);
  EXPECT_NEAR(Shift(p, OrthoZ(Ortho(), 700.0f, 1.0f, 0.0f), 1.0f), 200.0f / 826.0f, 0.01f);
}

TEST(VRSceneDepth, LayersNumberedWithoutScaleFitTheRange)
{
  // Epic Yarn's kind: the layers are twenty pictures apart.
  SceneDepth scene;
  const auto frame = [&] {
    Layer(&scene, Ortho(), 9000.0f, 1.0f);
    Layer(&scene, Ortho(), 5000.0f, 0.05f, 40);
    Layer(&scene, Ortho(), 4800.0f, 0.05f, 12);
    Layer(&scene, Ortho(), 1000.0f, 0.001f, 12);
  };
  Look(&scene, frame);
  const SceneDepthParams p = scene.Place(Ortho(), 1.0f, 0.0f, 0.0f);
  const auto at = [&](float depth) { return Shift(p, OrthoZ(Ortho(), depth, 1.0f, 0.0f), 1.0f); };
  // The two layers of the action are at the screen, in order.
  EXPECT_NEAR(at(5000.0f), 0.0f, 0.12f);
  EXPECT_NEAR(at(4800.0f), 0.0f, 0.12f);
  EXPECT_LT(at(4800.0f), at(5000.0f) - 0.05f);
  EXPECT_LE(at(9000.0f), 0.71f);
  EXPECT_GT(at(9000.0f), 0.6f);
  // Far in front: near the limit, and still in order.
  EXPECT_LT(at(1000.0f), -0.3f);
  EXPECT_LT(at(0.0f), at(1000.0f));
  EXPECT_GT(at(0.0f), MIN_SHIFT);
}

TEST(VRSceneDepth, ManyPiecesBehindDoNotTakeTheScreen)
{
  // New Super Mario Bros. Wii's first level: Mario .35, the ground .5 in one big draw, bushes .68,
  // and more pieces of hills and castle at .83 to .92.
  SceneDepth scene;
  const auto frame = [&] {
    Layer(&scene, Ortho(), 920.0f, 1.0f, 4);
    Layer(&scene, Ortho(), 830.0f, 0.1f, 24);
    Layer(&scene, Ortho(), 350.0f, 0.003f, 4);
    Layer(&scene, Ortho(), 500.0f, 0.6f, 4);
    Layer(&scene, Ortho(), 680.0f, 0.01f, 12);
  };
  Look(&scene, frame);
  const SceneDepthParams p = scene.Place(Ortho(), 1.0f, 0.0f, 0.0f);
  const auto at = [&](float depth) { return Shift(p, OrthoZ(Ortho(), depth, 1.0f, 0.0f), 1.0f); };
  EXPECT_NEAR(at(500.0f), 0.0f, 0.12f);
  EXPECT_GT(at(350.0f), -0.35f);
  EXPECT_GT(at(830.0f), 0.25f);
}

TEST(VRSceneDepth, LongLensAndItsBackdrop)
{
  // Return to Dream Land: a backdrop through 25.6 degrees, 36 to 136 away, then a level 836 to 846
  // away through 0.8 degrees.
  const SceneDraw backdrop = Lens(0.2272f);
  const SceneDraw level = Lens(0.00698f);
  SceneDepth scene;
  const auto frame = [&] {
    Layer(&scene, backdrop, 36.0f, 0.1f);
    Layer(&scene, backdrop, 136.0f, 1.0f);
    Layer(&scene, level, 836.0f, 0.02f, 60);
    Layer(&scene, level, 845.0f, 0.1f, 10);
  };
  Look(&scene, frame);
  ASSERT_TRUE(scene.IsActive());
  // The backdrop comes first, and lies behind everything in the level.
  scene.AddDraw(backdrop, false, 0.0f, 0.0f, 0.0f);
  const SceneDepthParams b = scene.Place(backdrop, 1.0f, 0.0f, 0.0f);
  scene.AddDraw(level, false, 0.0f, 0.0f, 0.0f);
  const SceneDepthParams l = scene.Place(level, 1.0f, 0.0f, 0.0f);
  EXPECT_NEAR(Shift(l, 0.0f, 836.0f), 0.0f, 1.0e-3f);
  EXPECT_GT(Shift(l, 0.0f, 845.0f), 0.2f);
  EXPECT_GE(Shift(b, 0.0f, 36.0f), Shift(l, 0.0f, 845.0f) - 1.0e-3f);
  EXPECT_GT(Shift(b, 0.0f, 136.0f), Shift(b, 0.0f, 36.0f));
}

TEST(VRSceneDepth, HudAndEffectsStayAtTheirPlace)
{
  SceneDepth scene;
  Look(&scene, [&] { SideScroller(&scene); });
  SceneDraw hud = Ortho();
  hud.depth_test = false;
  EXPECT_NEAR(Shift(scene.Place(hud, 1.0f, 0.0f, 0.0f), 0.7f, 1.0f), 0.0f, 1.0e-6f);
  EXPECT_NEAR(Shift(scene.Place(hud, 1.0f, 0.0f, -0.2f), 0.7f, 1.0f), -0.2f, 1.0e-6f);
  SceneDraw effect = Ortho();
  effect.effect = true;
  EXPECT_NEAR(Shift(scene.Place(effect, 1.0f, 0.0f, -0.2f), 0.7f, 1.0f), 0.0f, 1.0e-6f);
}

TEST(VRSceneDepth, AnOrdinaryCameraIsLeftAlone)
{
  SceneDepth scene;
  for (int i = 0; i < 100; ++i)
  {
    Layer(&scene, Lens(0.41f), 100.0f, 0.1f, 60);
    Layer(&scene, Ortho(), 10.0f, 0.1f, 20);
    scene.EndFrame(FRAME, SEPARATION);
    ASSERT_FALSE(scene.IsActive());
  }
}

TEST(VRSceneDepth, ABigHudDoesNotFlattenA3DGame)
{
  SceneDepth scene;
  Look(&scene, [&] {
    Layer(&scene, Lens(0.41f), 100.0f, 0.3f, 30);
    Layer(&scene, Ortho(), 10.0f, 0.01f, 90);
  });
  EXPECT_FALSE(scene.IsActive());
}

TEST(VRSceneDepth, MoreSeparationIsMoreDepth)
{
  float last = 0.0f;
  for (const float separation : {1.0f, 3.0f, 6.0f})
  {
    SceneDepth scene;
    Look(&scene, [&] { SideScroller(&scene); }, separation);
    const float far =
        Shift(scene.Place(Ortho(), 1.0f, 0.0f, 0.0f), OrthoZ(Ortho(), 900.0f, 1.0f, 0.0f), 1.0f);
    EXPECT_GT(far, last + 0.05f);
    EXPECT_LT(far, 0.9f);
    last = far;
  }
}

TEST(VRSceneDepth, OffIsOff)
{
  SceneDepth scene;
  Look(&scene, [&] { SideScroller(&scene); }, 0.0f);
  EXPECT_FALSE(scene.IsActive());
}

TEST(VRSceneDepth, AFadeDoesNotEndTheSceneAndDepthEases)
{
  SceneDepth scene;
  Look(&scene, [&] { SideScroller(&scene); });
  scene.EndFrame(FRAME, SEPARATION);
  EXPECT_TRUE(scene.IsActive());
  for (int i = 0; i < 30; ++i)
    scene.EndFrame(FRAME, SEPARATION);
  EXPECT_FALSE(scene.IsActive());

  Look(&scene, [&] { SideScroller(&scene); });
  // The action goes 100 units back: no jump in one frame, there after a few seconds.
  const auto shift = [&] {
    return Shift(scene.Place(Ortho(), 1.0f, 0.0f, 0.0f), OrthoZ(Ortho(), 600.0f, 1.0f, 0.0f), 1.0f);
  };
  const float before = shift();
  Layer(&scene, Ortho(), 600.0f, 0.05f, 40);
  scene.EndFrame(FRAME, SEPARATION);
  EXPECT_NEAR(shift(), before, 0.01f);
  for (int i = 0; i < 300; ++i)
  {
    Layer(&scene, Ortho(), 600.0f, 0.05f, 40);
    scene.EndFrame(FRAME, SEPARATION);
  }
  EXPECT_NEAR(shift(), 0.0f, 0.005f);
}
