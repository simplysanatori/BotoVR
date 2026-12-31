// Copyright 2026 AzaharFrame contributors
// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// Where the Secondary Screen goes: Azahar VR's tests of its screen_rig, for Boto VR's main screen.

#include <algorithm>
#include <array>
#include <cmath>

#include <gtest/gtest.h>

#include "Common/VR/PadFilter.h"
#include "Core/HW/WiiUPad.h"
#include "VideoCommon/VR/FrameUI/SecondScreen.h"
#include "VideoCommon/VR/FrameUI/gaze_dimmer.h"
#include "VideoCommon/VR/FrameUI/wrist_screen.h"
#include "VideoCommon/WiiUPicture.h"

using namespace VR::UI;
using namespace FrameXr::Input;
namespace Rig = FrameXr::Input::ScreenRig;

namespace
{
constexpr float DEG = 3.14159265f / 180.0f;
constexpr float WIDE = 16.0f / 9.0f;
constexpr float GAMEPAD = 854.0f / 480.0f;
const ScreenAnchor ANCHOR{{0.1f, 1.6f, -0.2f}, 0.4f};

PanelQuad MainScreen(const ScreenPlacement& placement, int curve)
{
  PanelQuad quad;
  quad.pose = PlaceScreen(ANCHOR, placement);
  quad.height_m = placement.height;
  quad.width_m = placement.height * WIDE;
  quad.visible = true;
  quad.curve_radius = curve ? CurveRadius(quad.width_m, curve) : 0.0f;
  return quad;
}

// A point of a drawn screen, in metres from its middle along its surface.
Vec3f OnScreen(const PanelQuad& q, float x, float y)
{
  const float r = q.curve_radius;
  return Transform(q.pose, r > 0.0f ?
                               Vec3f{r * std::sin(x / r), y, r * (1.0f - std::cos(x / r))} :
                               Vec3f{x, y, 0.0f});
}

// The whole range of the main screen's settings, and more or less in front.
template <typename F>
void EveryPlace(F&& f)
{
  for (const float distance : {0.5f, 1.0f, 2.0f, 3.5f, 10.0f})
  {
    for (const float height : {0.5f, 1.5f, 2.5f, 5.0f})
    {
      // Larger than that and the player is inside of it.
      if (height > distance * 2.0f)
        continue;
      for (const auto& [yaw, pitch] : {std::pair{0.0f, 0.0f}, {35.0f, 0.0f}, {-20.0f, 25.0f}})
      {
        for (const int curve : {0, 30, 90})
        {
          SCOPED_TRACE(testing::Message() << "distance " << distance << " height " << height
                                          << " yaw " << yaw << " pitch " << pitch << " curve "
                                          << curve);
          f(MainScreen({distance, height, yaw, pitch}, curve));
        }
      }
    }
  }
}

bool CoversMain(const PanelQuad& main, const PanelQuad& second)
{
  for (const float eye : {-0.032f, 0.032f})
  {
    const Vec3f from = ANCHOR.position + Vec3f{eye, 0.0f, 0.0f};
    for (int i = 0; i <= 12; ++i)
    {
      for (int j = 0; j <= 12; ++j)
      {
        const Vec3f at = OnScreen(second, (i / 12.0f - 0.5f) * second.width_m,
                                  (0.5f - j / 12.0f) * second.height_m);
        const QuadHit hit = IntersectQuad({from, Normalized(at - from)}, main);
        // Joined edges are on each other.
        if (hit.in_bounds && hit.v < 0.995f && hit.u < 0.995f)
          return true;
      }
    }
  }
  return false;
}
}  // namespace

TEST(VRSecondScreen, StackedIsAzaharVRsPlace)
{
  // 0.25 m under the main screen's edge, 0.5 m nearer, tilted back 45 degrees.
  const PanelQuad main = MainScreen({2.0f, 1.0f, 0.0f, 0.0f}, 0);
  const PanelQuad second = PlaceSecondScreen(ANCHOR, main, {}, {}, GAMEPAD);
  EXPECT_TRUE(second.visible);
  EXPECT_FLOAT_EQ(second.height_m, 0.5625f);
  EXPECT_FLOAT_EQ(second.width_m, 0.5625f * GAMEPAD);
  EXPECT_EQ(second.curve_radius, 0.0f);
  const Vec3f from_main = Transform(Inverse(main.pose), second.pose.position);
  EXPECT_NEAR(from_main.x, 0.0f, 1e-4f);
  EXPECT_NEAR(from_main.y, -0.75f, 1e-4f);
  EXPECT_NEAR(from_main.z, 0.5f, 1e-4f);
  const Vec3f normal = Rotate(Multiply(Conjugate(main.pose.orientation), second.pose.orientation),
                              {0.0f, 0.0f, 1.0f});
  EXPECT_NEAR(std::atan2(normal.y, normal.z) / DEG, 45.0f, 0.01f);
}

TEST(VRSecondScreen, NeverCoversTheMainScreen)
{
  for (const u32 layout : {Rig::kLayoutStacked, Rig::kLayoutSideBySide})
  {
    for (const float gap : {0.0f, 1.0f, 2.0f, 4.0f, 20.0f})
    {
      SCOPED_TRACE(testing::Message() << "layout " << layout << " gap " << gap);
      EveryPlace([&](const PanelQuad& main) {
        const PanelQuad second = PlaceSecondScreen(ANCHOR, main, {layout, gap}, {}, GAMEPAD);
        ASSERT_TRUE(std::isfinite(second.pose.position.x) && std::isfinite(second.pose.position.y) &&
                    std::isfinite(second.pose.position.z));
        ASSERT_FALSE(CoversMain(main, second));
      });
    }
  }
}

TEST(WiiUPad, TheHandsMotionIsTheGamePads)
{
  Common::VR::OpenXRControllerState hand;
  WiiUPadHandMotion motion;
  EXPECT_FALSE(motion.Update(hand, 1));

  // Flat and still.
  hand.aim_pose.valid = true;
  hand.grip_velocity = {.linear_valid = true, .angular_valid = true};
  auto now = motion.Update(hand, 10'000'000);
  ASSERT_TRUE(now);
  EXPECT_NEAR(now->accel[1], 1.0f, 1e-5f);
  EXPECT_NEAR(now->accel[2], 0.0f, 1e-5f);

  // Its upper edge straight up: the weight is on that edge, away from the player's side.
  const float s = std::sqrt(0.5f);
  hand.aim_pose.orientation = {s, 0.0f, 0.0f, s};
  // Turned about the vertical, to the left: about its own long way there.
  hand.grip_velocity.angular = {0.0f, 2.0f, 0.0f};
  now = motion.Update(hand, 20'000'000);
  EXPECT_NEAR(now->accel[1], 0.0f, 1e-5f);
  EXPECT_NEAR(now->accel[2], -1.0f, 1e-5f);
  EXPECT_NEAR(now->gyro[1], 0.0f, 1e-5f);
  EXPECT_NEAR(now->gyro[2], -2.0f, 1e-5f);

  // Lifted faster in 10 ms: more than its weight.
  hand.aim_pose.orientation = {0.0f, 0.0f, 0.0f, 1.0f};
  hand.grip_velocity.linear = {0.0f, 0.0980665f, 0.0f};
  now = motion.Update(hand, 30'000'000);
  EXPECT_NEAR(now->accel[1], 2.0f, 1e-3f);
  // The same sample again.
  EXPECT_NEAR(motion.Update(hand, 30'000'000)->accel[1], 2.0f, 1e-3f);
}

TEST(WiiUPad, TheHeadsMotionIsTheGamePads)
{
  Common::VR::OpenXRPoseState head;
  WiiUPadHandMotion motion;
  EXPECT_FALSE(motion.UpdateHead(head, 1));

  head.valid = true;
  head.orientation = {0.0f, 0.0f, 0.0f, 1.0f};
  ASSERT_TRUE(motion.UpdateHead(head, 10'000'000));
  // Two degrees to the left in 10 ms, and the same rest whichever sign the quaternion has.
  for (const float sign : {1.0f, -1.0f})
  {
    WiiUPadHandMotion again = motion;
    head.orientation = {0.0f, sign * std::sin(DEG), 0.0f, sign * std::cos(DEG)};
    const auto now = again.UpdateHead(head, 20'000'000);
    EXPECT_NEAR(now->gyro[0], 0.0f, 1e-3f);
    EXPECT_NEAR(now->gyro[1], 200.0f * DEG, 1e-3f);
    EXPECT_NEAR(now->gyro[2], 0.0f, 1e-3f);
    EXPECT_NEAR(now->accel[1], 1.0f, 1e-5f);
  }
  // Looking up: the weight goes to the lower edge.
  head.orientation = {std::sin(15.0f * DEG), 0.0f, 0.0f, std::cos(15.0f * DEG)};
  EXPECT_NEAR(motion.UpdateHead(head, 20'000'000)->accel[2], -0.5f, 1e-5f);
}

namespace Vis = FrameXr::Vis;

// The panel's front, top and reading direction for a hand held at `aim`.
TEST(VRSecondScreen, OnTheWristItFacesOutAndReadsUpright)
{
  constexpr float WIDTH = 0.16f;
  for (const Vis::WristHand hand : {Vis::WristHand::Left, Vis::WristHand::Right})
  {
    const bool left = hand == Vis::WristHand::Left;
    const float out = left ? -1.0f : 1.0f;
    // The back of the wrist, its outer side.
    const Posef back = Vis::WristScreenLocalPose(hand, false, WIDTH, {0.0f, -12});
    EXPECT_GT(Rotate(back.orientation, {0, 0, 1}).x * out, 0.95f);
    // Half way round it is the inside.
    const Posef inside = Vis::WristScreenLocalPose(hand, false, WIDTH, {180.0f, -12});
    EXPECT_LT(Rotate(inside.orientation, {0, 0, 1}).x * out, -0.95f);
    // Arm Position goes along the forearm, toward the hand as it gets larger: 24 cm from end to end.
    const Posef hand_side = Vis::WristScreenLocalPose(hand, false, WIDTH, {0.0f, 12});
    EXPECT_NEAR(Length(hand_side.position - back.position), 0.24f, 1e-4f);
    EXPECT_LT(hand_side.position.z, back.position.z);
    // Beside the wrist stats, out of their way.
    const Posef beside = Vis::WristScreenLocalPose(hand, true, WIDTH, {0.0f, -12});
    EXPECT_NEAR(Length(beside.position - back.position), 0.5f * Vis::kWristWidth + 0.09f, 1e-4f);
    EXPECT_GT(beside.position.z, back.position.z);
  }
}

TEST(VRSecondScreen, OnTheWristItShowsWhileItFacesTheEyes)
{
  Vis::WristScreen screen;
  const Posef head{Quatf{}, {0.0f, 1.6f, 0.0f}};
  // Held to play, ahead and below: the back of the left wrist faces away to the left.
  Posef aim{Quatf{}, {-0.2f, 1.2f, -0.35f}};
  EXPECT_FALSE(screen.Update(aim, Vis::WristHand::Left, false, 0.16f, {0.0f, 0}, head).shown);
  // The panel's front turned to the eyes, however the hand has to be held for that.
  const Posef local = Vis::WristScreenLocalPose(Vis::WristHand::Left, false, 0.16f, {0.0f, 0});
  const Posef facing{FromBasis({1, 0, 0}, {0, 1, 0}, {0, 0, 1}), {0.0f, 1.55f, -0.4f}};
  aim.orientation = Multiply(facing.orientation, Conjugate(local.orientation));
  aim.position = facing.position - Rotate(aim.orientation, local.position);
  const auto seen = screen.Update(aim, Vis::WristHand::Left, false, 0.16f, {0.0f, 0}, head);
  EXPECT_TRUE(seen.shown);
  EXPECT_NEAR(Rotate(seen.pose.orientation, {0, 1, 0}).y, 1.0f, 1e-3f);
  // The arm the other way round: the picture turns to stay upright.
  screen.Reset();
  const Quatf over{0.0f, 0.0f, 1.0f, 0.0f};
  aim.orientation = Multiply(over, aim.orientation);
  aim.position = facing.position - Rotate(aim.orientation, local.position);
  const auto turned = screen.Update(aim, Vis::WristHand::Left, false, 0.16f, {0.0f, 0}, head);
  EXPECT_TRUE(turned.shown);
  EXPECT_NEAR(Rotate(turned.pose.orientation, {0, 1, 0}).y, 1.0f, 1e-3f);
}

TEST(VRSecondScreen, GapZeroJoinsThem)
{
  for (const u32 layout : {Rig::kLayoutStacked, Rig::kLayoutSideBySide})
  {
    EveryPlace([&](const PanelQuad& main) {
      const PanelQuad second = PlaceSecondScreen(ANCHOR, main, {layout, 0.0f}, {}, GAMEPAD);
      ASSERT_NEAR(second.height_m, main.height_m, main.height_m * 1e-4f);
      ASSERT_NEAR(second.curve_radius, main.curve_radius, main.curve_radius * 1e-4f);
      for (const float at : {-0.5f, 0.0f, 0.5f})
      {
        const bool side = layout == Rig::kLayoutSideBySide;
        const Vec3f a = side ? OnScreen(main, main.width_m * 0.5f, at * main.height_m) :
                               OnScreen(main, at * main.width_m, -main.height_m * 0.5f);
        const Vec3f b = side ? OnScreen(second, -second.width_m * 0.5f, at * second.height_m) :
                               OnScreen(second, at * main.width_m, second.height_m * 0.5f);
        ASSERT_LT(Length(a - b), 0.002f);
      }
    });
  }
}

TEST(VRSecondScreen, DetachedStaysWhereItIs)
{
  const PanelQuad main = MainScreen({2.0f, 1.5f, 10.0f, 5.0f}, 0);
  for (const float gap : {0.0f, 4.0f})
  {
    const PanelQuad linked =
        PlaceSecondScreen(ANCHOR, main, {Rig::kLayoutSideBySide, gap}, {.scale = 1.5f}, GAMEPAD);
    const SecondPlace place = DetachSecondScreen(ANCHOR, linked);
    ASSERT_TRUE(place.on_its_own);
    // Wherever the main one goes from now on.
    const PanelQuad own = PlaceSecondScreen(ANCHOR, MainScreen({5.0f, 3.0f, -40.0f, 0.0f}, 30),
                                            {Rig::kLayoutStacked, 20.0f}, place, GAMEPAD);
    EXPECT_LT(Length(own.pose.position - linked.pose.position), 1e-3f);
    EXPECT_NEAR(own.height_m, linked.height_m, 1e-4f);
    EXPECT_NEAR(own.width_m, linked.width_m, 1e-3f);
    // Facing the player.
    const Vec3f normal = Rotate(own.pose.orientation, {0.0f, 0.0f, 1.0f});
    EXPECT_GT(Dot(normal, Normalized(ANCHOR.position - own.pose.position)), 0.999f);
  }
}

TEST(VRSecondScreen, MovesAsTheMainScreenDoes)
{
  SecondPlace place{true, 1.5f, 20.0f, -15.0f, 1.2f};
  EXPECT_EQ(WithScreenPlacement(place, ToScreenPlacement(place)), place);
  const ScreenPlacement moved = MoveWithStick(ToScreenPlacement(place), 0.0f, 1.0f, 0.1f);
  place = WithScreenPlacement(place, moved);
  EXPECT_GT(place.distance, 1.5f);
  EXPECT_FLOAT_EQ(place.scale, 1.2f);
}

TEST(VRSecondScreen, TheStickSizesItWithinItsLimits)
{
  EXPECT_FLOAT_EQ(Rig::SecondScaleWithStick(1.0f, 0.2f, 0.1f, 0.25f), 1.0f);
  EXPECT_NEAR(Rig::SecondScaleWithStick(1.0f, 1.0f, 0.1f, 0.25f), std::exp(0.05f), 1e-5f);
  EXPECT_FLOAT_EQ(Rig::SecondScaleWithStick(10.0f, 1.0f, 0.1f, 0.25f), 10.0f);
  EXPECT_FLOAT_EQ(Rig::SecondScaleWithStick(0.25f, -1.0f, 0.1f, 0.25f), 0.25f);
}

TEST(VRSecondScreen, FitsInTheWindow)
{
  for (const auto& [width, height] : {std::pair{1280, 720}, {1920, 1080}, {800, 1200}, {2560, 1080}})
  {
    for (const int layout : {0, 1})
    {
      for (const int gap : {0, 4, 20})
      {
        for (const float scale : {0.25f, 1.0f, 2.0f, 10.0f})
        {
          SCOPED_TRACE(testing::Message() << width << "x" << height << " layout " << layout
                                          << " gap " << gap << " scale " << scale);
          const auto [main, second] =
              WiiUVideo::PlaceInWindow(width, height, WIDE, GAMEPAD, layout, gap, scale);
          for (const auto& rect : {main, second})
          {
            EXPECT_GE(rect.left, -1);
            EXPECT_GE(rect.top, -1);
            EXPECT_LE(rect.right, width + 1);
            EXPECT_LE(rect.bottom, height + 1);
            EXPECT_NEAR(static_cast<float>(rect.GetWidth()) / rect.GetHeight(), WIDE, 0.05f);
          }
          if (layout == 1)
            EXPECT_GE(second.left, main.right - 1);
          else
            EXPECT_GE(second.top, main.bottom - 1);
          const bool touches = layout == 1 ? main.left <= 1 && second.right >= width - 1 :
                                             main.top <= 1 && second.bottom >= height - 1;
          const bool other = layout == 1 ?
                                 std::max(main.GetHeight(), second.GetHeight()) >= height - 1 :
                                 std::max(main.GetWidth(), second.GetWidth()) >= width - 1;
          EXPECT_TRUE(touches || other);
        }
      }
    }
  }
}

TEST(VRSecondScreen, ATouchingTriggerStaysFromTheGameUntilItIsLetGo)
{
  PadFilter filter;
  Controllers pads{};
  for (auto& pad : pads)
    pad.connected = true;
  s64 now = 0;
  const auto step = [&](float trigger, int touch_hand) {
    Controllers seen = pads;
    seen[1].trigger_value = trigger;
    filter.Update(&seen, now += 11'000'000, false, -1, -1, -1, touch_hand);
    return seen[1].trigger_value;
  };
  EXPECT_EQ(step(1.0f, -1), 1.0f);
  EXPECT_EQ(step(0.0f, -1), 0.0f);
  EXPECT_EQ(step(0.3f, 1), 0.0f);
  EXPECT_EQ(step(1.0f, 1), 0.0f);
  // The touch ended (the menu, a hidden screen), the trigger is still down.
  EXPECT_EQ(step(1.0f, -1), 0.0f);
  EXPECT_EQ(step(0.0f, -1), 0.0f);
  EXPECT_EQ(step(1.0f, -1), 1.0f);
}

// A screenshot has both, and no more than both.
TEST(VRSecondScreen, BothFitInAPicture)
{
  constexpr float GAMEPAD_ASPECT = 854.0f / 480.0f;
  for (const int layout : {0, 1})
  {
    for (const float scale : {0.5f, 1.0f, 3.0f})
    {
      const WiiUVideo::PicturePlaces places =
          WiiUVideo::PlaceInPicture(1920, 1080, GAMEPAD_ASPECT, layout, 10, scale);
      EXPECT_EQ(places.main.GetWidth(), 1920);
      EXPECT_EQ(places.main.GetHeight(), 1080);
      EXPECT_NEAR(places.second.GetHeight(), 540 * scale, 1);
      EXPECT_NEAR(places.second.GetWidth(), 540 * scale * GAMEPAD_ASPECT, 1);
      EXPECT_EQ(std::min(places.main.left, places.second.left), 0);
      EXPECT_EQ(std::min(places.main.top, places.second.top), 0);
      EXPECT_EQ(std::max(places.main.right, places.second.right), places.width);
      EXPECT_EQ(std::max(places.main.bottom, places.second.bottom), places.height);
      if (layout == 1)
        EXPECT_GT(places.second.left, places.main.right);
      else
        EXPECT_GT(places.second.top, places.main.bottom);
    }
  }
}

// Gaze-Dim Secondary Screen: dim while the eyes are on the main one, and at once bright again.
TEST(VRSecondScreen, DimUntilLookedAt)
{
  const PanelQuad main = MainScreen({}, 0);
  const PanelQuad second = PlaceSecondScreen(ANCHOR, main, {}, {}, GAMEPAD);
  const Posef head{main.pose.orientation, ANCHOR.position};
  const auto gaze_at = [&](const Vec3f& point) {
    const Vec3f d = Rotate(Conjugate(head.orientation), point - head.position);
    return std::array{d.x / -d.z, d.y / -d.z};
  };
  EXPECT_FALSE(LooksAtSecondScreen(head, gaze_at(main.pose.position), second));
  EXPECT_TRUE(LooksAtSecondScreen(head, gaze_at(second.pose.position), second));
  PanelQuad hidden = second;
  hidden.visible = false;
  EXPECT_FALSE(LooksAtSecondScreen(head, gaze_at(second.pose.position), hidden));

  // Foveated Rendering: the point of the picture that they look at.
  const auto point = PointOnScreen(head, gaze_at(second.pose.position), second);
  ASSERT_TRUE(point);
  EXPECT_NEAR((*point)[0], 0.5f, 0.001f);
  EXPECT_NEAR((*point)[1], 0.5f, 0.001f);
  const Posef corner = FrameXr::Input::PoseOnQuad(second, 0.25f, 0.9f);
  const auto lower_left = PointOnScreen(head, gaze_at(corner.position), second);
  ASSERT_TRUE(lower_left);
  EXPECT_NEAR((*lower_left)[0], 0.25f, 0.001f);
  EXPECT_NEAR((*lower_left)[1], 0.9f, 0.001f);
  EXPECT_FALSE(PointOnScreen(head, gaze_at(second.pose.position), hidden));

  constexpr float FRAME = 1.0f / 90.0f;
  FrameXr::GazeDimmer dimmer;
  const auto run = [&](float seconds, bool looks, bool sees, bool bright = false) {
    float now = 0.0f;
    for (float t = 0.0f; t < seconds; t += FRAME)
      now = dimmer.Update(true, looks, sees, bright, FRAME, FrameXr::GazeDimmer::DimBrightnessFor(70));
    return now;
  };
  EXPECT_FLOAT_EQ(run(0.4f, false, true), 1.0f);  // a glance away
  EXPECT_FLOAT_EQ(run(0.5f, false, true), 0.3f);
  EXPECT_FLOAT_EQ(run(0.2f, false, false), 0.3f);  // a blink
  EXPECT_FLOAT_EQ(run(0.12f, true, true), 1.0f);
  EXPECT_FLOAT_EQ(run(1.0f, false, true), 0.3f);
  EXPECT_FLOAT_EQ(run(1.0f, false, false), 1.0f);  // no eye tracking
  EXPECT_FLOAT_EQ(run(1.0f, false, true), 0.3f);
  EXPECT_FLOAT_EQ(run(0.12f, false, true, true), 1.0f);  // the menu is open
}
