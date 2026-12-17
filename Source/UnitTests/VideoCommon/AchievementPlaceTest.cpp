// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// SPDX-License-Identifier: GPL-3.0-or-later

// The achievement pop-up's seven spots: on a flat and a curved game screen, and in the view in
// Immersive, with the fallback when a spot is not in view (achievement_place.h).

#include <array>
#include <cmath>

#include <gtest/gtest.h>

#include "VideoCommon/VR/FrameUI/achievement_place.h"
#include "VideoCommon/VR/FrameUI/geometry.h"
#include "VideoCommon/VR/FrameUI/toast_corner.h"

using namespace FrameXr;
using namespace FrameXr::Achievements;
using Input::Posef;
using Input::Quatf;
using Input::Vec3f;

namespace
{
constexpr float DEG = 3.14159265f / 180.0f;
constexpr float CARD_ASPECT = 360.0f / 112.0f;  // the card's width per height (achievement_draw.h)
constexpr float SCREEN_W = 1.6f;
constexpr float SCREEN_H = 0.9f;

const Spot ALL[] = {Spot::TopLeft,    Spot::TopMiddle,    Spot::TopRight,       Spot::Centre,
                    Spot::BottomLeft, Spot::BottomMiddle, Spot::BottomRight};

Posef At(float x, float y, float z)
{
  Posef p;
  p.position = {x, y, z};
  return p;
}

Posef Screen()
{
  return At(0.0f, 0.0f, -2.0f);
}

// A card corner, in the frame of `pose`.
Vec3f Corner(const Toast::Placed& card, float sx, float sy)
{
  return Input::Transform(card.pose, {sx * card.width, sy * card.height, 0.0f});
}

// Two eyes, level, looking straight ahead, each `half_deg` either side.
std::array<Vis::EyeFov, 2> Eyes(float half_deg)
{
  std::array<Vis::EyeFov, 2> eyes;
  for (std::size_t i = 0; i < eyes.size(); ++i)
  {
    eyes[i].pose.position = {i == 0 ? -0.032f : 0.032f, 0.0f, 0.0f};
    eyes[i].left = eyes[i].down = -half_deg * DEG;
    eyes[i].right = eyes[i].up = half_deg * DEG;
  }
  return eyes;
}

Posef YawPose(float yaw_deg, float pitch_deg = 0.0f, float roll_deg = 0.0f, Vec3f pos = {})
{
  Posef p;
  p.position = pos;
  // Yaw about Y, then pitch about X, then roll about Z (applied in that order to the vector).
  const auto q = [](Vec3f axis, float deg) {
    const float h = deg * DEG * 0.5f;
    const float s = std::sin(h);
    return Quatf{axis.x * s, axis.y * s, axis.z * s, std::cos(h)};
  };
  p.orientation = Input::Normalized(Input::Multiply(
      q({0, 1, 0}, yaw_deg), Input::Multiply(q({1, 0, 0}, pitch_deg), q({0, 0, 1}, roll_deg))));
  return p;
}
}  // namespace

TEST(AchievementSpots, OrderIsTheSavedSettings)
{
  EXPECT_EQ(static_cast<int>(Spot::TopLeft), 0);
  EXPECT_EQ(static_cast<int>(Spot::TopMiddle), 1);
  EXPECT_EQ(static_cast<int>(Spot::TopRight), 2);
  EXPECT_EQ(static_cast<int>(Spot::Centre), 3);
  EXPECT_EQ(static_cast<int>(Spot::BottomLeft), 4);
  EXPECT_EQ(static_cast<int>(Spot::BottomMiddle), 5);
  EXPECT_EQ(static_cast<int>(Spot::BottomRight), 6);
  EXPECT_EQ(kSpotCount, 7);
  for (int i = 0; i < kSpotCount; ++i)
  {
    const auto spot = SpotFromIndex(i);
    ASSERT_TRUE(spot.has_value());
    EXPECT_EQ(static_cast<int>(*spot), i);
  }
  EXPECT_FALSE(SpotFromIndex(-1).has_value());
  EXPECT_FALSE(SpotFromIndex(kSpotCount).has_value());
}

TEST(AchievementSpots, SignsSayWhereEachSpotIs)
{
  const auto check = [](Spot s, int across, int up) {
    EXPECT_EQ(SignsOf(s).across, across);
    EXPECT_EQ(SignsOf(s).up, up);
  };
  check(Spot::TopLeft, -1, 1);
  check(Spot::TopMiddle, 0, 1);
  check(Spot::TopRight, 1, 1);
  check(Spot::Centre, 0, 0);
  check(Spot::BottomLeft, -1, -1);
  check(Spot::BottomMiddle, 0, -1);
  check(Spot::BottomRight, 1, -1);
}

TEST(AchievementSpots, FlatCardsSitInsideTheScreenAtTheirSpot)
{
  for (const Spot spot : ALL)
  {
    const auto card = OnScreenSpot(Screen(), spot, SCREEN_W, SCREEN_H, 0.0f, CARD_ASPECT);
    const SpotSigns signs = SignsOf(spot);
    const Vec3f centre = Input::Transform(Input::Inverse(Screen()), card.pose.position);
    EXPECT_NEAR(centre.z, 0.003f, 1e-4f) << "in the screen's plane, 3 mm in front";
    if (signs.across == 0) {
      EXPECT_NEAR(centre.x, 0.0f, 1e-5f);
    } else {
      EXPECT_GT(centre.x * static_cast<float>(signs.across), 0.0f);
    }
    if (signs.up == 0) {
      EXPECT_NEAR(centre.y, 0.0f, 1e-5f);
    } else {
      EXPECT_GT(centre.y * static_cast<float>(signs.up), 0.0f);
    }

    // All four corners inside the screen, the inset from the edges they sit on.
    const float inset = SCREEN_H * Toast::kScreenInset;
    for (const float sx : {-0.5f, 0.5f})
    {
      for (const float sy : {-0.5f, 0.5f})
      {
        const Vec3f c = Input::Transform(Input::Inverse(Screen()), Corner(card, sx, sy));
        EXPECT_LE(std::abs(c.x), SCREEN_W * 0.5f - inset * 0.5f);
        EXPECT_LE(std::abs(c.y), SCREEN_H * 0.5f - inset * 0.5f);
      }
    }
    if (signs.across == 1)
    {
      const Vec3f right = Input::Transform(Input::Inverse(Screen()), Corner(card, 0.5f, 0.0f));
      EXPECT_NEAR(right.x, SCREEN_W * 0.5f - inset, 1e-4f);
    }
    if (signs.across == -1)
    {
      const Vec3f left = Input::Transform(Input::Inverse(Screen()), Corner(card, -0.5f, 0.0f));
      EXPECT_NEAR(left.x, -SCREEN_W * 0.5f + inset, 1e-4f);
    }
    if (signs.up == 1)
    {
      const Vec3f top = Input::Transform(Input::Inverse(Screen()), Corner(card, 0.0f, 0.5f));
      EXPECT_NEAR(top.y, SCREEN_H * 0.5f - inset, 1e-4f);
    }
    if (signs.up == -1)
    {
      const Vec3f bottom = Input::Transform(Input::Inverse(Screen()), Corner(card, 0.0f, -0.5f));
      EXPECT_NEAR(bottom.y, -SCREEN_H * 0.5f + inset, 1e-4f);
    }
  }
}

TEST(AchievementSpots, TopRightIsTheSameAsTheToastCorner)
{
  for (const float radius : {0.0f, 2.0f})
  {
    const auto mine =
        OnScreenSpot(Screen(), Spot::TopRight, SCREEN_W, SCREEN_H, radius, CARD_ASPECT);
    const auto theirs =
        Vis::Toast::OnScreen(Screen(), SCREEN_W, SCREEN_H, radius, CARD_ASPECT);
    EXPECT_NEAR(mine.width, theirs.width, 1e-6f);
    EXPECT_NEAR(mine.height, theirs.height, 1e-6f);
    EXPECT_NEAR(mine.pose.position.x, theirs.pose.position.x, 1e-5f);
    EXPECT_NEAR(mine.pose.position.y, theirs.pose.position.y, 1e-5f);
    EXPECT_NEAR(mine.pose.position.z, theirs.pose.position.z, 1e-5f);
  }
}

TEST(AchievementSpots, CurvedCardsStayInFrontOfTheCylinder)
{
  constexpr float R = 2.0f;
  for (const Spot spot : ALL)
  {
    const auto card = OnScreenSpot(Screen(), spot, SCREEN_W, SCREEN_H, R, CARD_ASPECT);
    const SpotSigns signs = SignsOf(spot);
    // In the screen's frame the cylinder's axis is R in front of its centre.
    const Posef inverse = Input::Inverse(Screen());
    const Vec3f centre = Input::Transform(inverse, card.pose.position);
    if (signs.across != 0) {
      EXPECT_GT(centre.x * static_cast<float>(signs.across), 0.0f);
    }
    if (signs.up != 0) {
      EXPECT_GT(centre.y * static_cast<float>(signs.up), 0.0f);
    }
    EXPECT_NEAR(centre.z, R - std::sqrt(R * R - centre.x * centre.x), 0.01f);
    for (const float sx : {-0.5f, 0.5f})
    {
      for (const float sy : {-0.5f, 0.5f})
      {
        const Vec3f c = Input::Transform(inverse, Corner(card, sx, sy));
        const float dist = std::sqrt(c.x * c.x + (c.z - R) * (c.z - R));
        EXPECT_LE(dist, R + 1e-4f) << "no part of the card is behind the curve";
      }
    }
  }
}

TEST(AchievementSpots, ImmersiveSpotsAreAtTheirAngles)
{
  const Posef head;
  const auto eyes = Eyes(45.0f);
  for (const Spot spot : ALL)
  {
    const SpotSigns signs = SignsOf(spot);
    const auto card = ImmersiveSpot(head, spot, kImmersiveDistance, 0.5f, CARD_ASPECT);
    const Vec3f p = card.pose.position;
    EXPECT_NEAR(-p.z, kImmersiveDistance, 1e-4f) << "at the distance";
    const float yaw = std::atan2(p.x, -p.z) / DEG;
    const float pitch = std::atan2(p.y, -p.z) / DEG;
    EXPECT_NEAR(yaw, 18.0f * static_cast<float>(signs.across), 1e-2f);
    EXPECT_NEAR(pitch, 12.0f * static_cast<float>(signs.up), 1e-2f);
    EXPECT_TRUE(Vis::Toast::InView(eyes, card)) << "comfortably inside both eyes' view";
    // The card is square to the view, like a HUD: its front looks along the head's forward.
    const Vec3f normal = Input::Transform({card.pose.orientation, {}}, {0.0f, 0.0f, 1.0f});
    EXPECT_NEAR(normal.x, 0.0f, 1e-5f);
    EXPECT_NEAR(normal.y, 0.0f, 1e-5f);
    EXPECT_NEAR(normal.z, 1.0f, 1e-5f);
  }
}

TEST(AchievementSpots, ImmersiveCardFollowsTheYawNotThePitchOrRoll)
{
  const auto upright = ImmersiveSpot(YawPose(30.0f), Spot::TopRight, kImmersiveDistance, 0.5f,
                                     CARD_ASPECT);
  const auto tilted = ImmersiveSpot(YawPose(30.0f, 30.0f, 20.0f), Spot::TopRight,
                                    kImmersiveDistance, 0.5f, CARD_ASPECT);
  EXPECT_NEAR(tilted.pose.position.x, upright.pose.position.x, 1e-5f);
  EXPECT_NEAR(tilted.pose.position.y, upright.pose.position.y, 1e-5f);
  EXPECT_NEAR(tilted.pose.position.z, upright.pose.position.z, 1e-5f);
  EXPECT_NEAR(tilted.pose.orientation.x, upright.pose.orientation.x, 1e-5f);
  EXPECT_NEAR(tilted.pose.orientation.y, upright.pose.orientation.y, 1e-5f);
  EXPECT_NEAR(tilted.pose.orientation.z, upright.pose.orientation.z, 1e-5f);
  EXPECT_NEAR(tilted.pose.orientation.w, upright.pose.orientation.w, 1e-5f);
  const Vec3f up = Input::Transform({tilted.pose.orientation, {}}, {0.0f, 1.0f, 0.0f});
  EXPECT_NEAR(up.y, 1.0f, 1e-4f) << "the card is not tilted";
}

TEST(AchievementSpots, ImmersiveCardTurnsWithTheHeadsYaw)
{
  const float yaw = 30.0f;
  const Posef head = YawPose(yaw, 0.0f, 0.0f, {1.0f, 0.0f, 0.5f});
  const auto card = ImmersiveSpot(head, Spot::Centre, kImmersiveDistance, 0.5f, CARD_ASPECT);
  const float t = yaw * DEG;
  EXPECT_NEAR(card.pose.position.x, 1.0f - kImmersiveDistance * std::sin(t), 1e-4f);
  EXPECT_NEAR(card.pose.position.z, 0.5f - kImmersiveDistance * std::cos(t), 1e-4f);
}

TEST(AchievementSpots, ResolveFlatUsesTheSpotWhenItIsInView)
{
  const auto eyes = Eyes(45.0f);
  for (const Spot spot : ALL)
  {
    const auto r = ResolveOnScreen(eyes, Screen(), spot, SCREEN_W, SCREEN_H, 0.0f, CARD_ASPECT);
    EXPECT_EQ(r.used, Used::Spot);
    EXPECT_TRUE(Vis::Toast::InView(eyes, r.placed));
  }
}

TEST(AchievementSpots, ResolveFlatFallsBackToTheCentre)
{
  // A narrow view: the screen's edges are out of view, its middle is in.
  const auto eyes = Eyes(25.0f);
  const auto r = ResolveOnScreen(eyes, Screen(), Spot::TopLeft, SCREEN_W, SCREEN_H, 0.0f,
                                 CARD_ASPECT);
  EXPECT_EQ(r.used, Used::Centre);
  const auto centre = OnScreenSpot(Screen(), Spot::Centre, SCREEN_W, SCREEN_H, 0.0f, CARD_ASPECT);
  EXPECT_NEAR(r.placed.pose.position.x, centre.pose.position.x, 1e-6f);
  EXPECT_NEAR(r.placed.pose.position.y, centre.pose.position.y, 1e-6f);
  // The middle of the top edge is still in view here, so it stays at its spot.
  EXPECT_EQ(ResolveOnScreen(eyes, Screen(), Spot::TopMiddle, SCREEN_W, SCREEN_H, 0.0f,
                            CARD_ASPECT)
                .used,
            Used::Spot);
}

TEST(AchievementSpots, ResolveImmersiveFallsBackStepByStep)
{
  const Posef head;
  // 18 degrees either side (13 inside the margin): the cards at 18 degrees left, and the top
  // middle one (12 up, 3 more for its height), are out; the centre is in.
  const auto narrow = Eyes(18.0f);
  EXPECT_EQ(ResolveImmersive(narrow, head, Spot::TopLeft, 0.5f, CARD_ASPECT).used, Used::Centre);
  EXPECT_EQ(ResolveImmersive(narrow, head, Spot::TopMiddle, 0.5f, CARD_ASPECT).used, Used::Centre);
  EXPECT_EQ(ResolveImmersive(narrow, head, Spot::Centre, 0.5f, CARD_ASPECT).used, Used::Spot);
  // Barely any view: even the centre is out, so the card goes ahead and farther off.
  const auto tiny = Eyes(6.0f);
  const auto ahead = ResolveImmersive(tiny, head, Spot::BottomRight, 0.5f, CARD_ASPECT);
  EXPECT_EQ(ahead.used, Used::Ahead);
  EXPECT_NEAR(-ahead.placed.pose.position.z, kImmersiveFarDistance, 1e-4f);
}

TEST(AchievementFollow, StepsTowardTheTargetByTime)
{
  const Posef from = At(0.0f, 0.0f, 0.0f);
  const Posef to = At(1.0f, 0.0f, 0.0f);
  EXPECT_FLOAT_EQ(FollowStep(from, to, 0.0f).position.x, 0.0f) << "no time, no move";
  EXPECT_FLOAT_EQ(FollowStep(to, to, 0.1f).position.x, 1.0f) << "already there";
  const float a = FollowStep(from, to, 1.0f / 60.0f).position.x;
  EXPECT_GT(a, 0.0f);
  EXPECT_LT(a, 0.1f) << "gently: a fraction of the gap in a frame";
  // A long step is cut short, so it does not jump.
  const float long_step = FollowStep(from, to, 10.0f).position.x;
  EXPECT_NEAR(long_step, 1.0f - std::exp(-kFollowRate * 0.25f), 1e-5f);
}

TEST(AchievementFollow, ConvergesAndKeepsTheRotationUnit)
{
  Posef current = YawPose(0.0f);
  const Posef target = YawPose(90.0f, 0.0f, 0.0f, {1.0f, 0.0f, 1.0f});
  for (int i = 0; i < 180; ++i)
  {
    current = FollowStep(current, target, 1.0f / 60.0f);
    const Quatf& q = current.orientation;
    EXPECT_NEAR(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w, 1.0f, 1e-4f);
  }
  EXPECT_NEAR(current.position.x, 1.0f, 1e-3f);
  EXPECT_NEAR(current.position.z, 1.0f, 1e-3f);
  const Vec3f fwd = Input::Transform({current.orientation, {}}, {0.0f, 0.0f, -1.0f});
  EXPECT_NEAR(fwd.x, -1.0f, 1e-2f) << "turned 90 degrees to the left";
}

TEST(AchievementFollow, TakesTheShortWayRound)
{
  const Posef target = YawPose(10.0f);
  Posef flipped = target;
  flipped.orientation = {-target.orientation.x, -target.orientation.y, -target.orientation.z,
                         -target.orientation.w};
  const Posef start = YawPose(0.0f);
  const Quatf a = FollowStep(start, target, 0.05f).orientation;
  const Quatf b = FollowStep(start, flipped, 0.05f).orientation;
  EXPECT_NEAR(a.x, b.x, 1e-5f);
  EXPECT_NEAR(a.y, b.y, 1e-5f);
  EXPECT_NEAR(a.w, b.w, 1e-5f);
}
