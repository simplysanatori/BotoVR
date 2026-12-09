// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.

#include <cmath>
#include <vector>

#include <gtest/gtest.h>

#include "VideoCommon/VR/eye_foveation.h"

using namespace VR::Foveation;

namespace
{
constexpr float PI = 3.14159265f;

Quat AboutY(float degrees)
{
  const float half = degrees * PI / 360.0f;
  return {0.f, std::sin(half), 0.f, std::cos(half)};
}

Quat AboutX(float degrees)
{
  const float half = degrees * PI / 360.0f;
  return {std::sin(half), 0.f, 0.f, std::cos(half)};
}
}  // namespace

TEST(EyeFoveation, RingsAreKeptInTheirRanges)
{
  EXPECT_EQ(ClampRings(40, 70, 2, 4), (Rings{40, 70, 2, 4}));
  EXPECT_EQ(ClampRings(0, 500, -1, 9), (Rings{MIN_INNER_PCT, MAX_MIDDLE_PCT, 0, MAX_RATE}));
}

TEST(EyeFoveation, RatesAreVulkanShadingRates)
{
  EXPECT_EQ(RateByte(0), 0);         // 1x1
  EXPECT_EQ(RateByte(1), 1);         // 1x2
  EXPECT_EQ(RateByte(2), 5);         // 2x2
  EXPECT_EQ(RateByte(3), 6);         // 2x4
  EXPECT_EQ(RateByte(4), 10);        // 4x4
  EXPECT_EQ(RateByte(99), 10);
}

TEST(EyeFoveation, TheRingsGoOutFromTheCentre)
{
  const Rings rings{40, 70, 2, 4};
  EXPECT_EQ(RateForDistance(rings, 0.0f), RateByte(0));
  EXPECT_EQ(RateForDistance(rings, 0.39f), RateByte(0));
  EXPECT_EQ(RateForDistance(rings, 0.5f), RateByte(2));
  EXPECT_EQ(RateForDistance(rings, 0.9f), RateByte(4));
  // A middle ring inside the inner one is no ring at all.
  const Rings inside{60, 30, 2, 4};
  EXPECT_EQ(RateForDistance(inside, 0.59f), RateByte(0));
  EXPECT_EQ(RateForDistance(inside, 0.61f), RateByte(4));
}

TEST(EyeFoveation, TheLayerFollowsTheCentre)
{
  const Rings rings{20, 40, 2, 4};
  constexpr std::uint32_t W = 20, H = 10;
  std::vector<std::uint8_t> layer(W * H);
  // A 640x320 picture in texels of 32 pixels, looking to its right third.
  FillRateLayer(layer.data(), W, H, 32, 32, {0.f, 0.f, 640.f, 320.f}, 0.8f, 0.5f, rings);
  EXPECT_EQ(layer[5 * W + 16], RateByte(0));   // where the eyes look
  EXPECT_EQ(layer[5 * W + 10], RateByte(4));   // the old centre is now the edge
  EXPECT_EQ(layer[0 * W + 0], RateByte(4));
}

TEST(EyeFoveation, TheLayerIsOfThePictureRegion)
{
  const Rings rings{20, 40, 2, 4};
  constexpr std::uint32_t W = 20, H = 10;
  std::vector<std::uint8_t> layer(W * H);
  // The picture is the right half of the image: its centre is three quarters across.
  FillRateLayer(layer.data(), W, H, 32, 32, {320.f, 0.f, 320.f, 320.f}, 0.5f, 0.5f, rings);
  EXPECT_EQ(layer[5 * W + 15], RateByte(0));
  EXPECT_EQ(layer[5 * W + 5], RateByte(4));
}

TEST(EyeFoveation, GazeStraightAheadIsTheMiddle)
{
  const auto ahead = GazeTangents({});
  ASSERT_TRUE(ahead.has_value());
  EXPECT_NEAR((*ahead)[0], 0.0f, 1e-5f);
  EXPECT_NEAR((*ahead)[1], 0.0f, 1e-5f);
  // 45 degrees to the right (a turn about +Y to the right is negative) and up.
  const auto right = GazeTangents(AboutY(-45.0f));
  ASSERT_TRUE(right.has_value());
  EXPECT_NEAR((*right)[0], 1.0f, 1e-4f);
  const auto up = GazeTangents(AboutX(30.0f));
  ASSERT_TRUE(up.has_value());
  EXPECT_NEAR((*up)[1], std::tan(30.0f * PI / 180.0f), 1e-4f);
  // Far off, or no orientation: nothing.
  EXPECT_FALSE(GazeTangents(AboutY(-80.0f)).has_value());
  EXPECT_FALSE(GazeTangents({0.f, 0.f, 0.f, 0.f}).has_value());
}

TEST(EyeFoveation, ATurnedEyeSeesTheGazeTurnedBack)
{
  // An eye turned 10 degrees out to the left sees the head's forward 10 degrees to its right.
  const auto seen = InEye({0.f, 0.f}, AboutY(10.0f));
  ASSERT_TRUE(seen.has_value());
  EXPECT_NEAR((*seen)[0], std::tan(10.0f * PI / 180.0f), 1e-4f);
  EXPECT_NEAR((*seen)[1], 0.0f, 1e-5f);
  // An eye straight ahead sees what the head sees.
  const auto same = InEye({0.3f, -0.2f}, {});
  ASSERT_TRUE(same.has_value());
  EXPECT_NEAR((*same)[0], 0.3f, 1e-5f);
  EXPECT_NEAR((*same)[1], -0.2f, 1e-5f);
}

TEST(EyeFoveation, TangentsBecomeAPointOfThePicture)
{
  // An asymmetric eye: more to the left (towards the nose of a right eye).
  const Fov fov{-1.2f, 0.8f, 1.0f, -1.0f};
  const auto ahead = PicturePoint(fov, {0.f, 0.f});
  EXPECT_NEAR(ahead[0], 0.6f, 1e-5f);
  EXPECT_NEAR(ahead[1], 0.5f, 1e-5f);
  const auto up_right = PicturePoint(fov, {0.8f, 1.0f});
  EXPECT_NEAR(up_right[0], 1.0f, 1e-5f);
  EXPECT_NEAR(up_right[1], 0.0f, 1e-5f);
  const auto beyond = PicturePoint(fov, {5.f, -5.f});
  EXPECT_EQ(beyond[0], 1.0f);
  EXPECT_EQ(beyond[1], 1.0f);
}

TEST(EyeFoveation, TheGazeIsSmoothedAndHeldThroughABlink)
{
  GazeFilter filter;
  constexpr std::int64_t MS = 1'000'000;
  EXPECT_FALSE(filter.Update(std::nullopt, 0).has_value());
  auto g = filter.Update(std::array<float, 2>{0.4f, 0.0f}, 0);
  ASSERT_TRUE(g.has_value());
  EXPECT_FLOAT_EQ((*g)[0], 0.4f);  // the first sample is taken as it is
  g = filter.Update(std::array<float, 2>{0.0f, 0.2f}, 10 * MS);
  EXPECT_FLOAT_EQ((*g)[0], 0.2f);
  EXPECT_FLOAT_EQ((*g)[1], 0.1f);
  // A blink keeps the last gaze...
  g = filter.Update(std::nullopt, 200 * MS);
  ASSERT_TRUE(g.has_value());
  EXPECT_FLOAT_EQ((*g)[0], 0.2f);
  // ...until it is too long.
  EXPECT_FALSE(filter.Update(std::nullopt, 300 * MS).has_value());
  // After a long gap a new sample is not mixed with the old one.
  g = filter.Update(std::array<float, 2>{-0.5f, 0.0f}, 1000 * MS);
  EXPECT_FLOAT_EQ((*g)[0], -0.5f);
}
