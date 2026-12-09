// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <vector>

#include <gtest/gtest.h>

#include "VideoCommon/VR/FrameUI/VrMenu.h"
#include "VideoCommon/VR/Perf/Optimize.h"

using namespace VR::Optimize;

namespace
{
// A second of a game at 60 frames a second on a 120 Hz headset.
Sample Second(int scale, double gpu_ms, uint32_t left_out = 0)
{
  Sample s;
  s.period_ms = 1000.0 / 120.0;
  s.game_frames = 60;
  s.gpu_ms = gpu_ms;
  s.pairs = 60 + left_out;
  s.left_out = left_out;
  s.scale = scale;
  return s;
}

std::vector<Sample> Seconds(int scale, double gpu_ms, uint32_t left_out = 0)
{
  return std::vector<Sample>(SECONDS, Second(scale, gpu_ms, left_out));
}
}  // namespace

TEST(VROptimize, AFrameAtAnotherScale)
{
  EXPECT_DOUBLE_EQ(GpuAt(4.0, 2, 2), 4.0);
  // 30 % stays, the rest goes with the pixels.
  EXPECT_DOUBLE_EQ(GpuAt(4.0, 2, 4), 4.0 * (0.3 + 0.7 * 4.0));
  EXPECT_DOUBLE_EQ(GpuAt(4.0, 0, 4), 4.0);
}

TEST(VROptimize, TheSettingIsTwoStepsUnderTheTop)
{
  EXPECT_EQ(CeilingOf(1, STEPS), 3);
  EXPECT_EQ(CeilingOf(4, STEPS), 6);
  EXPECT_EQ(CeilingOf(7, STEPS), 8);
  EXPECT_EQ(CeilingOf(3, 0), 3);
  EXPECT_EQ(SettingFor(5, STEPS), 3);
  EXPECT_EQ(SettingFor(3, STEPS), 1);
  // No setting has a top of 2 or 1.
  EXPECT_EQ(SettingFor(2, STEPS), 1);
  EXPECT_EQ(SettingFor(1, STEPS), 1);
}

TEST(VROptimize, RoomGoesOneStepUp)
{
  // 2 ms at 3x is far under 80 % of 8.3 ms: one step more, never two.
  const Plan p = Decide(Seconds(3, 2.0));
  EXPECT_TRUE(p.measured);
  EXPECT_EQ(p.from, 3);
  EXPECT_EQ(p.scale, 4);
  EXPECT_EQ(p.setting, 2);
  EXPECT_FALSE(p.seed);
}

TEST(VROptimize, AFullGpuGoesDown)
{
  // 9 ms at 4x does not fit 6.7 ms; at 3x it is 9 * (0.3 + 0.7 * 9 / 16) = 6.24 ms.
  const Plan p = Decide(Seconds(4, 9.0));
  EXPECT_EQ(p.scale, 3);
  EXPECT_EQ(p.setting, 1);
  EXPECT_FALSE(p.seed);
  EXPECT_LE(p.load_ms, LOAD_SHARE * p.period_ms);
}

TEST(VROptimize, LeftOutPairsKeepItFromGoingUp)
{
  // Room, but 10 % of the pairs were left out.
  EXPECT_EQ(Decide(Seconds(3, 2.0, 6)).scale, 3);
}

TEST(VROptimize, WithoutGpuTimeOnlyTroubleCounts)
{
  const Plan calm = Decide(Seconds(3, 0.0));
  EXPECT_FALSE(calm.measured);
  EXPECT_EQ(calm.scale, 3);
  EXPECT_EQ(Decide(Seconds(3, 0.0, 6)).scale, 2);
}

TEST(VROptimize, ALowScaleIsTheGamesLevel)
{
  // 2x has no setting with that top: Internal Resolution 1x, the game starts at 2x.
  const Plan p = Decide(Seconds(2, 6.0));
  EXPECT_EQ(p.scale, 2);
  EXPECT_EQ(p.setting, 1);
  EXPECT_TRUE(p.seed);
}

TEST(VROptimize, NothingJudgedIsOneX)
{
  std::vector<Sample> paused = Seconds(3, 2.0);
  for (Sample& s : paused)
    s.live = false;
  const Plan p = Decide(paused);
  EXPECT_EQ(p.scale, 1);
  EXPECT_EQ(p.setting, 1);
}

TEST(VROptimize, TheProbeSettlesThenMeasures)
{
  Probe probe;
  EXPECT_EQ(probe.Note(Second(3, 2.0), "GZ2E01"), Probe::Step::Idle);
  probe.Start("GZ2E01");
  for (int i = 0; i < SETTLE_SECONDS; ++i)
    EXPECT_EQ(probe.Note(Second(3, 2.0), "GZ2E01"), Probe::Step::Measuring);
  EXPECT_TRUE(probe.Seconds().empty());
  for (int i = 0; i < SECONDS - 1; ++i)
    EXPECT_EQ(probe.Note(Second(3, 2.0), "GZ2E01"), Probe::Step::Measuring);
  EXPECT_EQ(probe.Percent(), 90);
  EXPECT_EQ(probe.Note(Second(3, 2.0), "GZ2E01"), Probe::Step::Done);
  EXPECT_FALSE(probe.Running());
}

TEST(VROptimize, APauseSettlesAgain)
{
  Probe probe;
  probe.Start("GZ2E01");
  for (int i = 0; i < SETTLE_SECONDS + 3; ++i)
    probe.Note(Second(3, 2.0), "GZ2E01");
  ASSERT_EQ(probe.Seconds().size(), 3u);
  Sample paused = Second(3, 2.0);
  paused.live = false;
  probe.Note(paused, "GZ2E01");
  probe.Note(Second(3, 2.0), "GZ2E01");
  EXPECT_EQ(probe.Seconds().size(), 3u);
}

TEST(VROptimize, AnotherGameOrTooLongStops)
{
  Probe probe;
  probe.Start("GZ2E01");
  EXPECT_EQ(probe.Note(Second(3, 2.0), "GALE01"), Probe::Step::Stopped);
  probe.Start("GZ2E01");
  Sample paused = Second(3, 2.0);
  paused.live = false;
  Probe::Step step = Probe::Step::Measuring;
  for (int i = 0; i <= GIVE_UP_SECONDS && step == Probe::Step::Measuring; ++i)
    step = probe.Note(paused, "GZ2E01");
  EXPECT_EQ(step, Probe::Step::Stopped);
}

// Under Dynamic Resolution, as in Azahar VR (Graphics opens with Stereoscopic 3D).
TEST(VROptimize, GraphicsHasOptimize)
{
  VR::UI::MenuState s;
  s.tab = VR::UI::MenuTab::Settings;
  s.section = VR::UI::MenuSection::Graphics;
  // Past the Stereoscopic 3D rows.
  s.scroll[static_cast<std::size_t>(VR::UI::MenuSection::Graphics)] = 5 * 64.0f;
  auto widgets = VR::UI::VrMenu::Layout(s);
  auto row = std::ranges::find(widgets, VR::UI::MenuItem::Optimize, &VR::UI::MenuWidget::item);
  ASSERT_NE(row, widgets.end());
  EXPECT_TRUE(row->disabled);
  EXPECT_EQ(row->tooltip, "Optimize needs a running game.");

  s.settings.has_game = true;
  widgets = VR::UI::VrMenu::Layout(s);
  row = std::ranges::find(widgets, VR::UI::MenuItem::Optimize, &VR::UI::MenuWidget::item);
  ASSERT_NE(row, widgets.end());
  EXPECT_FALSE(row->disabled);
  EXPECT_EQ(VR::UI::VrMenu::At(widgets, row->rect.Cx(), row->rect.Cy()), &*row);

  s.section = VR::UI::MenuSection::General;
  widgets = VR::UI::VrMenu::Layout(s);
  EXPECT_EQ(std::ranges::find(widgets, VR::UI::MenuItem::Optimize, &VR::UI::MenuWidget::item),
            widgets.end());
}
