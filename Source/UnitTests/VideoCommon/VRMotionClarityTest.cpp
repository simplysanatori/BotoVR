// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// SPDX-License-Identifier: GPL-3.0-or-later

// Black Frame Insertion's rules (FrameUI/motion_clarity.h), from Azahar VR's tests: which
// refreshes show the picture and which the black image, at 60 and 30 pictures a second on 120 Hz,
// through stalls, late pictures and the menu, and only at 120 Hz.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "VideoCommon/VR/FrameUI/motion_clarity.h"

namespace MC = FrameXr::MotionClarity;

namespace
{
// Runs `refreshes` refreshes of a game whose pictures each stay `every` refreshes, and returns
// the decisions as a string: 'P' shown, 'B' black.
std::string Play(MC::Scheduler& s, uint32_t every, int refreshes, uint64_t& picture, bool on = true,
                bool steady = true, std::vector<MC::Why>* whys = nullptr)
{
  std::string out;
  for (int i = 0; i < refreshes; i++)
  {
    if (i % static_cast<int>(every) == 0)
      picture++;
    const MC::Decision d = s.Next({on, steady, picture});
    out += d.show ? 'P' : 'B';
    if (whys)
      whys->push_back(d.why);
  }
  return out;
}

int64_t Period(double hz)
{
  return static_cast<int64_t>(1e9 / hz + 0.5);
}
}  // namespace

TEST(VRMotionClarity, SixtyPicturesOn120HzEachOnOneRefresh)
{
  MC::Scheduler s;
  uint64_t pic = 0;
  std::vector<MC::Why> learn_whys;
  const std::string learn = Play(s, 2, 18, pic, true, true, &learn_whys);
  EXPECT_EQ(learn, "PBPBPBPBPBPBPBPBPB");
  EXPECT_EQ(learn_whys[0], MC::Why::Learning);
  EXPECT_EQ(learn_whys[16], MC::Why::Fresh);
  EXPECT_TRUE(s.Fast());
  EXPECT_EQ(s.Mean(), 2.0f);
  EXPECT_EQ(s.LateAfter(), 3u);
  std::string expect;
  for (int i = 0; i < 20; i++)
    expect += "PB";
  EXPECT_EQ(Play(s, 2, 40, pic), expect);
  EXPECT_EQ(MC::LitShare(20, 20), 0.5f);
}

TEST(VRMotionClarity, ThirtyPicturesAreHeld)
{
  MC::Scheduler s;
  uint64_t pic = 0;
  Play(s, 4, 40, pic);
  EXPECT_FALSE(s.Fast());
  EXPECT_EQ(s.Mean(), 4.0f);
  std::vector<MC::Why> whys;
  EXPECT_EQ(Play(s, 4, 16, pic, true, true, &whys), std::string(16, 'P'));
  EXPECT_EQ(whys.back(), MC::Why::Slow);
}

TEST(VRMotionClarity, TheRateChangesWithHysteresis)
{
  MC::Scheduler s;
  uint64_t pic = 0;
  Play(s, 2, 40, pic);
  ASSERT_TRUE(s.Fast());
  Play(s, 3, 48, pic);
  EXPECT_EQ(s.Mean(), 3.0f);
  EXPECT_TRUE(s.Fast());
  Play(s, 4, 64, pic);
  EXPECT_FALSE(s.Fast());
  Play(s, 3, 48, pic);
  EXPECT_FALSE(s.Fast());
  Play(s, 2, 32, pic);
  EXPECT_TRUE(s.Fast());
}

TEST(VRMotionClarity, AStallIsNeverDarkForLong)
{
  MC::Scheduler s;
  uint64_t pic = 0;
  Play(s, 2, 40, pic);
  ASSERT_TRUE(s.Fast());
  pic++;
  std::string stall;
  for (int i = 0; i < 240; i++)
    stall += s.Next({true, true, pic}).show ? 'P' : 'B';
  EXPECT_EQ(stall.find("PP"), std::string::npos);
  EXPECT_EQ(stall.find("BBB"), std::string::npos);
  EXPECT_TRUE(s.Fast());
  EXPECT_EQ(s.LateAfter(), 3u);
}

TEST(VRMotionClarity, TheMenuFlashesOnTheBeatAndNoPictureLearnsAnew)
{
  MC::Scheduler s;
  uint64_t pic = 0;
  Play(s, 2, 40, pic);
  EXPECT_EQ(Play(s, 2, 10, pic, true, false), "PBPBPBPBPB");
  std::string paused;
  for (int i = 0; i < 120; i++)
    paused += s.Next({true, false, pic}).show ? 'P' : 'B';
  EXPECT_EQ(paused.find("PP"), std::string::npos);
  EXPECT_EQ(paused.find("BB"), std::string::npos);
  // Off: shown on every refresh.
  pic++;
  EXPECT_EQ(s.Next({false, true, pic}).why, MC::Why::Off);
  EXPECT_TRUE(s.Next({false, true, pic}).show);
  // No picture (Immersive, or no game): learns anew.
  EXPECT_TRUE(s.Next({true, true, 0}).show);
  EXPECT_FALSE(s.Fast());
}

TEST(VRMotionClarity, OnlyAt120Hz)
{
  EXPECT_TRUE(MC::EvenRate(Period(120.0)));
  EXPECT_TRUE(MC::EvenRate(Period(119.9)));
  EXPECT_FALSE(MC::EvenRate(Period(72.0)));
  EXPECT_FALSE(MC::EvenRate(Period(90.0)));
  EXPECT_FALSE(MC::EvenRate(Period(144.0)));
  EXPECT_FALSE(MC::EvenRate(Period(60.0)));
  EXPECT_TRUE(MC::EvenRate(0));
  EXPECT_EQ(MC::UnevenHz(Period(90.0)), 90);
  EXPECT_EQ(MC::UnevenHz(Period(120.0)), 0);

  const int settle = MC::RateGate::kSettleFrames;
  MC::RateGate g;
  auto o = g.Next(true, Period(90.0));
  EXPECT_FALSE(o.on);
  EXPECT_EQ(o.say, MC::RateGate::Say::Held);
  o = g.Next(true, Period(90.0));
  EXPECT_EQ(o.say, MC::RateGate::Say::None);
  for (int i = 1; i < settle; ++i)
    EXPECT_FALSE(g.Next(true, Period(120.0)).on);
  o = g.Next(true, Period(120.0));
  EXPECT_TRUE(o.on);
  EXPECT_EQ(o.say, MC::RateGate::Say::Again);
  // One frame predicted at 60 Hz changes nothing.
  EXPECT_TRUE(g.Next(true, Period(60.0)).on);
  EXPECT_TRUE(g.Next(true, Period(120.0)).on);
}

TEST(VRMotionClarity, APalGameIsHeld)
{
  // 50 pictures a second on 120 Hz: 2, 2, 3, 2, 3 refreshes each (a mean of 2.4).
  MC::Scheduler s;
  uint64_t pic = 0;
  for (int i = 0; i < 40; i++)
  {
    pic++;
    const int every = (i % 5 == 2 || i % 5 == 4) ? 3 : 2;
    for (int k = 0; k < every; k++)
      s.Next({true, true, pic});
  }
  EXPECT_NEAR(s.Mean(), 2.4f, 0.13f);
  EXPECT_FALSE(MC::EvenGameRate(s.Mean()));
  EXPECT_TRUE(MC::EvenGameRate(2.0f));
  EXPECT_TRUE(MC::EvenGameRate(2.125f));
  EXPECT_TRUE(MC::EvenGameRate(0.0f));
}
