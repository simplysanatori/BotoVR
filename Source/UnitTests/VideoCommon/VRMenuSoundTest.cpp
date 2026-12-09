// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// SPDX-License-Identifier: GPL-3.0-or-later

// Menu Sounds: the click's file read and shaped, and the cues made here (FrameUI/ui_sound.h).
// Made-up files only: nothing of Steam's is in the tree.

#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "VideoCommon/VR/FrameUI/ui_sound.h"

using namespace FrameXr::UiSound;

namespace
{
void Put32(std::vector<uint8_t>& b, uint32_t v)
{
  for (int i = 0; i < 4; i++)
    b.push_back(static_cast<uint8_t>(v >> (8 * i)));
}
void Put16(std::vector<uint8_t>& b, uint16_t v)
{
  b.push_back(static_cast<uint8_t>(v));
  b.push_back(static_cast<uint8_t>(v >> 8));
}

// A WAVE file of `frames` frames, every sample `value`, with a chunk before "fmt " to skip.
std::vector<uint8_t> Wav(int channels, int rate, int frames, int16_t value, int bits = 16)
{
  std::vector<uint8_t> b{'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E'};
  b.insert(b.end(), {'L', 'I', 'S', 'T'});
  Put32(b, 3);
  b.insert(b.end(), {1, 2, 3, 0});  // odd size: padded
  b.insert(b.end(), {'f', 'm', 't', ' '});
  Put32(b, 16);
  Put16(b, 1);
  Put16(b, static_cast<uint16_t>(channels));
  Put32(b, static_cast<uint32_t>(rate));
  Put32(b, static_cast<uint32_t>(rate * channels * bits / 8));
  Put16(b, static_cast<uint16_t>(channels * bits / 8));
  Put16(b, static_cast<uint16_t>(bits));
  b.insert(b.end(), {'d', 'a', 't', 'a'});
  Put32(b, static_cast<uint32_t>(frames * channels * 2));
  for (int i = 0; i < frames * channels; i++)
    Put16(b, static_cast<uint16_t>(value));
  return b;
}
}  // namespace

TEST(VRMenuSound, WaveIsCutFadedAndQuieter)
{
  const auto clip = DecodeWav(Wav(2, 44100, 44100, 10000), 0.5f, 150, 40);
  ASSERT_TRUE(clip);
  EXPECT_EQ(clip->rate, 44100);
  const std::size_t frames = 44100 * 150 / 1000;
  ASSERT_EQ(clip->samples.size(), frames * 2);
  EXPECT_EQ(clip->samples[0], 5000);  // the gain
  EXPECT_EQ(clip->samples[1], 5000);
  // The fade: down to near nothing at the end, never louder than the gain.
  EXPECT_LT(clip->samples[(frames - 1) * 2], 50);
  for (const int16_t s : clip->samples)
  {
    EXPECT_LE(s, 5000);
    EXPECT_GE(s, 0);
  }
}

TEST(VRMenuSound, MonoBecomesStereoAndAShortFileStaysShort)
{
  const auto clip = DecodeWav(Wav(1, 48000, 480, -8000), 1.0f, 150, 0);
  ASSERT_TRUE(clip);
  ASSERT_EQ(clip->samples.size(), 960u);
  EXPECT_EQ(clip->samples[0], -8000);
  EXPECT_EQ(clip->samples[1], -8000);
}

TEST(VRMenuSound, AnythingElsePlaysNothing)
{
  EXPECT_FALSE(DecodeWav({}, 0.5f, 150, 40));
  EXPECT_FALSE(DecodeWav(Wav(2, 44100, 100, 1, 8), 0.5f, 150, 40));  // 8-bit
  auto riff = Wav(2, 44100, 100, 1);
  riff[8] = 'X';  // not WAVE
  EXPECT_FALSE(DecodeWav(riff, 0.5f, 150, 40));
  auto cut = Wav(2, 44100, 100, 1);
  cut.resize(40);  // ends inside "fmt "
  EXPECT_FALSE(DecodeWav(cut, 0.5f, 150, 40));
}

TEST(VRMenuSound, SteamsSoundIsLookedForInSteamsFoldersOnly)
{
  const auto paths = ClickPaths("/home/u", "");
  ASSERT_EQ(paths.size(), 2u);
  EXPECT_EQ(paths[0], "/home/u/.local/share/Steam/steamui/sounds/deck_ui_navigation.wav");
  EXPECT_EQ(paths[1], "/home/u/.steam/steam/steamui/sounds/deck_ui_navigation.wav");
  const auto xdg = ClickPaths("/home/u", "/data");
  ASSERT_EQ(xdg.size(), 3u);
  EXPECT_EQ(xdg[0], "/data/Steam/steamui/sounds/deck_ui_navigation.wav");
  EXPECT_TRUE(ClickPaths("", "relative").empty());
}

TEST(VRMenuSound, CuesAreShortQuietAndEndInSilence)
{
  for (int i = 0; i < static_cast<int>(Cue::Count); ++i)
  {
    const Clip clip = SynthesizeCue(static_cast<Cue>(i), 48000);
    EXPECT_EQ(clip.rate, 48000);
    ASSERT_FALSE(clip.samples.empty());
    // Under 40 ms, stereo, and never above an eighth of full scale.
    EXPECT_LE(clip.samples.size() / 2, 48000u * 40 / 1000);
    EXPECT_EQ(clip.samples.size() % 2, 0u);
    for (const int16_t s : clip.samples)
      EXPECT_LE(std::abs(s), 32767 / 8);
    EXPECT_LE(std::abs(clip.samples.back()), 64);
  }
}
