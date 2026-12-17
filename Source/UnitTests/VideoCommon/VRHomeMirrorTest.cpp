// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// SPDX-License-Identifier: GPL-3.0-or-later

#include <gtest/gtest.h>

#include <cmath>
#include <vector>

#include "VideoCommon/VR/FrameUI/home_mirror.h"

using VR::UI::HomeMirror;
using Type = Common::VR::HomePanelEvent::Type;
using Button = Common::VR::HomePanelEvent::Button;

namespace
{
constexpr s64 MS = 1'000'000;

// A 1.6 m by 0.9 m panel 1.5 m ahead, facing the viewer at the origin.
FrameXr::Input::PanelQuad Panel()
{
  FrameXr::Input::PanelQuad quad;
  quad.pose.position = {0.0f, 0.0f, -1.5f};
  quad.width_m = 1.6f;
  quad.height_m = 0.9f;
  quad.visible = true;
  return quad;
}

// The right hand at the origin, pointing at (x, y) on the panel's plane.
HomeMirror::Input Pointing(s64 time_ns, float x, float y, float trigger = 0.0f)
{
  HomeMirror::Input in;
  in.time_ns = time_ns;
  auto& hand = in.hands[1];
  hand.active = true;
  hand.trigger = trigger;
  // Rotation about Y then X that turns -Z towards (x, y, -1.5): small angles are enough here.
  const float yaw = -std::atan2(x, 1.5f);
  const float pitch = std::atan2(y, std::hypot(x, 1.5f));
  const float cy = std::cos(yaw / 2), sy = std::sin(yaw / 2);
  const float cp = std::cos(pitch / 2), sp = std::sin(pitch / 2);
  hand.aim.orientation = {cy * sp, sy * cp, -sy * sp, cy * cp};
  return in;
}

struct Recorder
{
  std::vector<Common::VR::HomePanelEvent> events;
  HomeMirror mirror{[this](const Common::VR::HomePanelEvent& e) { events.push_back(e); }};
  std::vector<Type> Types() const
  {
    std::vector<Type> types;
    for (const auto& e : events)
      types.push_back(e.type);
    return types;
  }
};
}  // namespace

TEST(VRHomeMirror, PointsAndClicks)
{
  Recorder r;
  r.mirror.Update(Panel(), Pointing(0, 0.0f, 0.0f));
  ASSERT_EQ(r.Types(), std::vector<Type>{Type::Move});
  EXPECT_NEAR(r.events[0].u, 0.5f, 0.01f);
  EXPECT_NEAR(r.events[0].v, 0.5f, 0.01f);
  r.mirror.Update(Panel(), Pointing(20 * MS, 0.0f, 0.0f, 1.0f));
  r.mirror.Update(Panel(), Pointing(40 * MS, 0.0f, 0.0f, 0.0f));
  EXPECT_EQ(r.Types(), (std::vector<Type>{Type::Move, Type::Press, Type::Release}));
  EXPECT_EQ(r.events[1].button, Button::Left);
}

TEST(VRHomeMirror, TopLeftIsZero)
{
  Recorder r;
  r.mirror.Update(Panel(), Pointing(0, -0.4f, 0.225f));
  ASSERT_EQ(r.events.size(), 1u);
  EXPECT_NEAR(r.events[0].u, 0.25f, 0.02f);
  EXPECT_NEAR(r.events[0].v, 0.25f, 0.02f);
}

TEST(VRHomeMirror, ATriggerHeldAtTheStartIsNoClick)
{
  Recorder r;
  r.mirror.Update(Panel(), Pointing(0, 0.0f, 0.0f, 1.0f));
  r.mirror.Update(Panel(), Pointing(20 * MS, 0.0f, 0.0f, 0.0f));
  EXPECT_EQ(r.Types(), std::vector<Type>{Type::Move});
}

TEST(VRHomeMirror, ASecondClickNearbyLandsOnTheSamePoint)
{
  Recorder r;
  r.mirror.Update(Panel(), Pointing(0, 0.0f, 0.0f));
  r.mirror.Update(Panel(), Pointing(10 * MS, 0.0f, 0.0f, 1.0f));
  r.mirror.Update(Panel(), Pointing(60 * MS, 0.0f, 0.0f, 0.0f));
  // The ray jerks 2 cm with the second pull: still the first point.
  r.mirror.Update(Panel(), Pointing(200 * MS, 0.02f, 0.0f, 1.0f));
  r.mirror.Update(Panel(), Pointing(250 * MS, 0.02f, 0.0f, 0.0f));
  std::vector<float> press_u;
  for (const auto& e : r.events)
  {
    if (e.type == Type::Press)
      press_u.push_back(e.u);
  }
  ASSERT_EQ(press_u.size(), 2u);
  EXPECT_FLOAT_EQ(press_u[0], press_u[1]);
}

TEST(VRHomeMirror, OffThePanelTheTriggerDoesNothing)
{
  Recorder r;
  r.mirror.Update(Panel(), Pointing(0, 3.0f, 0.0f));
  r.mirror.Update(Panel(), Pointing(20 * MS, 3.0f, 0.0f, 1.0f));
  EXPECT_TRUE(r.events.empty());
}

TEST(VRHomeMirror, BIsEscapeAndRightStickClickRightClicks)
{
  Recorder r;
  auto in = Pointing(0, 0.0f, 0.0f);
  r.mirror.Update(Panel(), in);
  in.time_ns = 20 * MS;
  in.b = true;
  r.mirror.Update(Panel(), in);
  in.b = false;
  in.time_ns = 40 * MS;
  in.right_stick_click = true;
  r.mirror.Update(Panel(), in);
  in.time_ns = 100 * MS;
  in.right_stick_click = false;
  r.mirror.Update(Panel(), in);
  EXPECT_EQ(r.Types(),
            (std::vector<Type>{Type::Move, Type::Escape, Type::Press, Type::Release}));
  EXPECT_EQ(r.events[2].button, Button::Right);
}

TEST(VRHomeMirror, RightStickClickHeldRecentres)
{
  Recorder r;
  auto in = Pointing(0, 0.0f, 0.0f);
  r.mirror.Update(Panel(), in);
  in.right_stick_click = true;
  in.time_ns = 20 * MS;
  EXPECT_FALSE(r.mirror.Update(Panel(), in).recentre);
  in.time_ns = 1100 * MS;
  EXPECT_TRUE(r.mirror.Update(Panel(), in).recentre);
  in.right_stick_click = false;
  in.time_ns = 1200 * MS;
  r.mirror.Update(Panel(), in);
  for (const auto& e : r.events)
    EXPECT_NE(e.type, Type::Press);
}

TEST(VRHomeMirror, StickScrolls)
{
  Recorder r;
  auto in = Pointing(0, 0.0f, 0.0f);
  r.mirror.Update(Panel(), in);
  in.hands[1].stick_y = 1.0f;
  float wheel = 0.0f;
  for (int i = 1; i <= 30; ++i)
  {
    in.time_ns = i * 16 * MS;
    r.mirror.Update(Panel(), in);
  }
  for (const auto& e : r.events)
  {
    if (e.type == Type::Wheel)
      wheel += e.wheel;
  }
  // About half a second at full tilt: about 6 notches, up.
  EXPECT_GT(wheel, 4.0f);
  EXPECT_LT(wheel, 8.0f);
}

TEST(VRHomeMirror, HideLetsGo)
{
  Recorder r;
  r.mirror.Update(Panel(), Pointing(0, 0.0f, 0.0f));
  r.mirror.Update(Panel(), Pointing(20 * MS, 0.0f, 0.0f, 1.0f));
  r.mirror.Hide();
  EXPECT_EQ(r.Types(),
            (std::vector<Type>{Type::Move, Type::Press, Type::Release, Type::Leave}));
}
