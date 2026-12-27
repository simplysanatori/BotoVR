// Copyright 2026 Boto VR
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <vector>

#include <gtest/gtest.h>

#include "Core/WiiU/WiiUSound.h"

namespace
{
constexpr size_t BLOCK = 576;
constexpr size_t BLOCKS = 160;  // about two seconds

int Tone(size_t i, double hz, double volume)
{
  constexpr double PI = 3.14159265358979;
  return static_cast<int>(
      std::lround(volume * std::sin(2.0 * PI * hz * static_cast<double>(i) / 48000.0)));
}

using Sound = std::function<int(size_t)>;

int Music(size_t i)
{
  return Tone(i, 220, 6000) + Tone(i, 1375, 3000);
}
int Voice(size_t i)
{
  return Tone(i, 517, 5000);
}
int Both(size_t i)
{
  return Music(i) + Voice(i);
}
// Never the same again, as music is.
int Song(size_t i)
{
  const double t = static_cast<double>(i) / 48000.0;
  return static_cast<int>(std::lround(4000.0 * std::sin(700.0 * t + 90.0 * std::sin(3.1 * t)) +
                                      3000.0 * std::sin(1900.0 * t + 300.0 * std::sin(0.7 * t))));
}
int Silence(size_t)
{
  return 0;
}

// Both channels alike.
std::vector<s16> Mix(const Sound& tv, const Sound& gamepad, size_t blocks = BLOCKS,
                     std::vector<int>* lags = nullptr)
{
  std::vector<s16> out;
  WiiU::SoundMix mix([&out](const s16* samples, size_t frames) {
    out.insert(out.end(), samples, samples + frames * 2);
  });
  std::vector<s16> block(BLOCK * 2);
  for (size_t n = 0; n < blocks; ++n)
  {
    for (const bool is_tv : {true, false})
    {
      for (size_t i = 0; i < block.size(); ++i)
        block[i] = static_cast<s16>((is_tv ? tv : gamepad)(n * BLOCK + i / 2));
      if (is_tv)
        mix.PushTV(block.data(), BLOCK);
      else
        mix.PushGamePad(block.data(), BLOCK);
    }
  }
  if (lags)
    *lags = mix.GetLags();
  return out;
}

// The largest one, after the first half second.
int Difference(const std::vector<s16>& out, const Sound& expected)
{
  EXPECT_EQ(out.size(), BLOCKS * BLOCK * 2);
  int most = 0;
  for (size_t i = 48000; i < out.size(); ++i)
    most = std::max(most, std::abs(out[i] - expected(i / 2)));
  return most;
}
}  // namespace

TEST(WiiUSound, TheSameOnBothIsThereOnce)
{
  EXPECT_LE(Difference(Mix(Music, Music), Music), 1);
  // Louder or quieter on the GamePad.
  EXPECT_LE(Difference(Mix(Music, [](size_t i) { return Music(i) * 2; }), Music), 1);
  EXPECT_LE(Difference(Mix(Music, [](size_t i) { return Music(i) / 3; }), Music), 1);
}

TEST(WiiUSound, WhatOnlyOneHasIsThere)
{
  EXPECT_EQ(Difference(Mix(Silence, Voice), Voice), 0);
  EXPECT_EQ(Difference(Mix(Music, Silence), Music), 0);
  EXPECT_EQ(Difference(Mix(Music, Voice), Both), 0);
  // The TV's sound and one of its own.
  EXPECT_LE(Difference(Mix(Music, Both), Both), 300);
}

int MostAtTheEnd(const std::vector<s16>& out, const Sound& expected)
{
  int most = 0;
  for (size_t i = out.size() - 48000; i < out.size(); ++i)
    most = std::max(most, std::abs(out[i] - expected(i / 2)));
  return most;
}

// No echo.
TEST(WiiUSound, TheTwoAreLinedUp)
{
  const auto tv = [](size_t i) { return Song(i + 10000); };
  for (const int late : {-3168, -48, 288, 4000})
  {
    const auto shifted = [late](size_t i) {
      return Song(static_cast<size_t>(static_cast<int>(i) + 10000 - late));
    };
    std::vector<int> lags;
    const std::vector<s16> out = Mix(tv, shifted, 4 * BLOCKS, &lags);
    EXPECT_EQ(lags, (std::vector{0, late}));
    EXPECT_LE(MostAtTheEnd(out, tv), 1) << late;
  }
  // Nothing alike: nothing moves.
  std::vector<int> lags;
  Mix(Song, Voice, 4 * BLOCKS, &lags);
  EXPECT_EQ(lags, std::vector{0});
}

// Nintendo Land: some sounds are early on the GamePad, others are not.
TEST(WiiUSound, SomeEarlyAndSomeNot)
{
  const auto tv = [](size_t i) { return Song(i + 10000); };
  const auto gamepad = [](size_t i) { return Song(i + 13168) + Song(i + 10000) / 2; };
  std::vector<int> lags;
  const std::vector<s16> out = Mix(tv, gamepad, 4 * BLOCKS, &lags);
  EXPECT_EQ(lags, (std::vector{0, -3168}));
  EXPECT_LE(MostAtTheEnd(out, tv), 60);
}

// The delay changes by a little, as when a game starts its streams again: the old one is corrected.
TEST(WiiUSound, ALagIsCorrected)
{
  const auto tv = [](size_t i) { return Song(i + 10000); };
  const auto gamepad = [](size_t i) {
    return Song(i + (i < 2 * BLOCKS * BLOCK ? 13170 : 13160));
  };
  std::vector<int> lags;
  const std::vector<s16> out = Mix(tv, gamepad, 8 * BLOCKS, &lags);
  EXPECT_EQ(lags, (std::vector{0, -3160}));
  EXPECT_LE(MostAtTheEnd(out, tv), 1);
}

TEST(WiiUSound, TheTVDoesNotWaitForTheGamePad)
{
  size_t frames = 0;
  WiiU::SoundMix mix([&frames](const s16*, size_t count) { frames += count; });
  const std::vector<s16> block(BLOCK * 2, 100);
  for (int i = 0; i < 10; ++i)
    mix.PushTV(block.data(), BLOCK);
  EXPECT_EQ(frames, 9 * BLOCK);
}
