// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <gtest/gtest.h>

#include <cmath>

#include "VideoCommon/VR/FlatPanelFrames.h"

namespace
{
float Scale(float degrees)
{
  return 1.0f / std::tan(degrees * 0.5f * 3.14159265f / 180.0f);
}

// `frames` of a scene with that field of view, with a sky and a weapon of their own.
bool Play(VR::SceneZoom* zoom, float degrees, int frames)
{
  bool zoomed = false;
  for (int i = 0; i < frames; ++i)
  {
    for (int draw = 0; draw < 40; ++draw)
      zoom->AddDraw(Scale(degrees));
    for (int draw = 0; draw < 5; ++draw)
      zoom->AddDraw(Scale(60.0f));
    zoomed = zoom->EndFrame();
  }
  return zoomed;
}
}  // namespace

TEST(VRFlatPanelFrames, FramesWithOneLayerGoOnThePanel)
{
  VR::FlatPanelFrames frames;
  frames.OnFrame(true, false);
  frames.OnFrame(false, false);
  EXPECT_FALSE(frames.IsOnPanel());  // one alone is no video
  frames.OnFrame(false, false);
  EXPECT_TRUE(frames.IsOnPanel());
  EXPECT_TRUE(frames.IsDrawnNatively());

  // The next frames were still drawn for the panel.
  frames.OnFrame(true, false);
  EXPECT_TRUE(frames.IsOnPanel());
  EXPECT_FALSE(frames.IsDrawnNatively());
  frames.OnFrame(true, false);
  EXPECT_TRUE(frames.IsOnPanel());
  frames.OnFrame(true, false);
  EXPECT_FALSE(frames.IsOnPanel());

  frames.OnFrame(false, false);
  frames.OnFrame(true, false);
  frames.OnFrame(false, false);
  EXPECT_FALSE(frames.IsOnPanel());
}

TEST(VRFlatPanelFrames, AStateLoadIsNoVideo)
{
  VR::FlatPanelFrames frames;
  frames.OnFrame(false, false);
  frames.OnFrame(false, false);
  frames.OnStateLoaded();
  EXPECT_FALSE(frames.IsOnPanel());
  for (int i = 0; i < 9; ++i)
    frames.OnFrame(false, false);
  EXPECT_FALSE(frames.IsOnPanel());
  frames.OnFrame(false, false);
  EXPECT_TRUE(frames.IsOnPanel());

  frames.OnStateLoaded();
  frames.OnFrame(true, false);
  frames.OnFrame(false, false);
  frames.OnFrame(false, false);
  EXPECT_TRUE(frames.IsOnPanel());
}

TEST(VRFlatPanelFrames, AZoomIsDrawnForThePanelFirst)
{
  VR::FlatPanelFrames frames;
  frames.OnFrame(true, false);
  EXPECT_FALSE(frames.IsDrawnNatively());
  frames.OnFrame(true, true);
  EXPECT_TRUE(frames.IsDrawnNatively());
  EXPECT_FALSE(frames.IsOnPanel());
  frames.OnFrame(true, true);
  EXPECT_TRUE(frames.IsOnPanel());
  for (int i = 0; i < 3; ++i)
    frames.OnFrame(true, false);
  EXPECT_FALSE(frames.IsOnPanel());
  EXPECT_FALSE(frames.IsDrawnNatively());
}

TEST(VRSceneZoom, AScopeIsAZoomAndABoostIsNone)
{
  VR::SceneZoom zoom;
  EXPECT_FALSE(Play(&zoom, 45.0f, 120));
  EXPECT_FALSE(Play(&zoom, 60.0f, 60));
  EXPECT_FALSE(Play(&zoom, 38.0f, 60));
  EXPECT_FALSE(Play(&zoom, 45.0f, 60));
  EXPECT_FALSE(Play(&zoom, 15.0f, 2));
  EXPECT_TRUE(Play(&zoom, 15.0f, 2));
  // A menu or a video in between has no camera.
  EXPECT_TRUE(zoom.EndFrame());
  EXPECT_TRUE(Play(&zoom, 10.0f, 600));
  EXPECT_FALSE(Play(&zoom, 45.0f, 3));
}

TEST(VRSceneZoom, ASlowZoomCounts)
{
  VR::SceneZoom zoom;
  Play(&zoom, 50.0f, 120);
  bool zoomed = false;
  for (int i = 0; i < 90; ++i)
    zoomed = Play(&zoom, 50.0f - i * 0.4f, 1);
  EXPECT_TRUE(zoomed);
}

TEST(VRSceneZoom, AGameWithADistantCameraIsNotZoomedIn)
{
  VR::SceneZoom zoom;
  EXPECT_FALSE(Play(&zoom, 20.0f, 300));
  // A wide title screen before it: only for a while.
  zoom.Reset();
  Play(&zoom, 60.0f, 60);
  EXPECT_TRUE(Play(&zoom, 20.0f, 60));
  EXPECT_FALSE(Play(&zoom, 20.0f, 3600));
}
