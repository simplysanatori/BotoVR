// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// SPDX-License-Identifier: GPL-3.0-or-later

// The unlock sound's pure parts: the built-in chime, WAV decoding, the volume and enable setters,
// and that playing never blocks (achievement_sound.h). No audio device is needed.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "Common/FileUtil.h"
#include "VideoCommon/VR/FrameUI/UnlockSounds.h"
#include "VideoCommon/VR/FrameUI/achievement_sound.h"

using namespace FrameXr::Achievements::Sound;

namespace
{
void Put16(std::vector<uint8_t>& out, uint32_t v)
{
  out.push_back(static_cast<uint8_t>(v & 0xff));
  out.push_back(static_cast<uint8_t>(v >> 8));
}

void Put32(std::vector<uint8_t>& out, uint32_t v)
{
  Put16(out, v & 0xffff);
  Put16(out, v >> 16);
}

// A RIFF/WAVE file: `format` 1 is PCM; `samples` are the frames' values, one per channel.
std::vector<uint8_t> Wav(uint16_t format, uint16_t channels, uint32_t rate, uint16_t bits,
                         const std::vector<int16_t>& samples)
{
  std::vector<uint8_t> out;
  const uint32_t data_bytes = static_cast<uint32_t>(samples.size()) * 2;
  out.insert(out.end(), {'R', 'I', 'F', 'F'});
  Put32(out, 36 + data_bytes);
  out.insert(out.end(), {'W', 'A', 'V', 'E'});
  out.insert(out.end(), {'f', 'm', 't', ' '});
  Put32(out, 16);
  Put16(out, format);
  Put16(out, channels);
  Put32(out, rate);
  Put32(out, rate * channels * bits / 8);
  Put16(out, static_cast<uint16_t>(channels * bits / 8));
  Put16(out, bits);
  out.insert(out.end(), {'d', 'a', 't', 'a'});
  Put32(out, data_bytes);
  for (const int16_t s : samples)
  {
    Put16(out, static_cast<uint16_t>(s));
  }
  return out;
}
}  // namespace

TEST(AchievementSound, ChimeIsAShortQuietStereoCue)
{
  const Clip clip = SynthesizeUnlock(48000);
  EXPECT_EQ(clip.rate, 48000);
  ASSERT_EQ(clip.samples.size() % 2, 0u);
  const std::size_t frames = clip.samples.size() / 2;
  EXPECT_NEAR(static_cast<double>(frames) / 48000.0, 0.45, 0.001);
  int peak = 0;
  for (std::size_t i = 0; i < frames; ++i)
  {
    EXPECT_EQ(clip.samples[i * 2], clip.samples[i * 2 + 1]) << "the same in both ears";
    peak = std::max(peak, std::abs(static_cast<int>(clip.samples[i * 2])));
  }
  EXPECT_GT(peak, 3000) << "audible";
  EXPECT_LT(peak, 0.8 * 32767) << "never near full scale";
  EXPECT_EQ(clip.samples.front(), 0) << "starts from silence, no click";
  EXPECT_LT(std::abs(clip.samples.back()), 50) << "ends in silence, no pop";
}

TEST(AchievementSound, ChimeFollowsTheRate)
{
  const Clip clip = SynthesizeUnlock(22050);
  EXPECT_EQ(clip.rate, 22050);
  EXPECT_NEAR(static_cast<double>(clip.samples.size() / 2) / 22050.0, 0.45, 0.001);
  EXPECT_EQ(SynthesizeUnlock(1).rate, 8000) << "a silly rate is clamped";
}

TEST(AchievementSound, DecodesMonoPcmAndDoublesItForTwoEars)
{
  const std::vector<int16_t> frames = {1000, -1000, 2000, -2000};
  const auto clip = DecodeWav(Wav(1, 1, 22050, 16, frames), 1.0f, 2000, 0);
  ASSERT_TRUE(clip.has_value());
  EXPECT_EQ(clip->rate, 22050);
  ASSERT_EQ(clip->samples.size(), 8u);
  EXPECT_EQ(clip->samples[0], 1000);
  EXPECT_EQ(clip->samples[1], 1000);
  EXPECT_EQ(clip->samples[6], -2000);
  EXPECT_EQ(clip->samples[7], -2000);
}

TEST(AchievementSound, DecodesStereoAndAppliesGain)
{
  const std::vector<int16_t> frames = {1000, -400, 2000, -800};
  const auto clip = DecodeWav(Wav(1, 2, 44100, 16, frames), 0.5f, 2000, 0);
  ASSERT_TRUE(clip.has_value());
  ASSERT_EQ(clip->samples.size(), 4u);
  EXPECT_EQ(clip->samples[0], 500);
  EXPECT_EQ(clip->samples[1], -200);
  EXPECT_EQ(clip->samples[2], 1000);
  EXPECT_EQ(clip->samples[3], -400);
}

TEST(AchievementSound, CutsToMaxMsWithAFadeAtTheEnd)
{
  std::vector<int16_t> frames(48000, 10000); // one second, flat
  const auto clip = DecodeWav(Wav(1, 1, 48000, 16, frames), 1.0f, 100, 20);
  ASSERT_TRUE(clip.has_value());
  EXPECT_EQ(clip->samples.size() / 2, 4800u) << "100 ms at 48 kHz";
  EXPECT_EQ(clip->samples[0], 10000);
  EXPECT_LT(std::abs(clip->samples[clip->samples.size() - 2]), 2000) << "faded out at the end";
}

TEST(AchievementSound, AcceptsExtensibleFormatWithPcmInside)
{
  auto bytes = Wav(1, 1, 48000, 16, {500, -500});
  // Switch the fmt chunk to WAVE_FORMAT_EXTENSIBLE with a 40-byte body and PCM as the sub-format.
  std::vector<uint8_t> ext(bytes.begin(), bytes.begin() + 12);
  ext.insert(ext.end(), {'f', 'm', 't', ' '});
  Put32(ext, 40);
  Put16(ext, 0xFFFE);
  Put16(ext, 1);
  Put32(ext, 48000);
  Put32(ext, 96000);
  Put16(ext, 2);
  Put16(ext, 16);
  Put16(ext, 22);
  Put16(ext, 16);
  Put32(ext, 4);
  Put16(ext, 1); // sub-format: PCM
  ext.insert(ext.end(), 14, 0);
  ext.insert(ext.end(), {'d', 'a', 't', 'a'});
  Put32(ext, 4);
  Put16(ext, 500);
  Put16(ext, static_cast<uint16_t>(-500));
  EXPECT_TRUE(DecodeWav(ext, 1.0f, 2000, 0).has_value());
}

TEST(AchievementSound, RefusesWhatItCannotPlay)
{
  EXPECT_FALSE(DecodeWav({}, 1.0f, 2000, 0).has_value());
  const std::string text = "not a sound at all, really";
  EXPECT_FALSE(DecodeWav(std::vector<uint8_t>(text.begin(), text.end()), 1.0f, 2000, 0).has_value());
  EXPECT_FALSE(DecodeWav(Wav(1, 1, 48000, 8, {1, 2, 3}), 1.0f, 2000, 0).has_value()) << "8-bit";
  EXPECT_FALSE(DecodeWav(Wav(3, 1, 48000, 16, {1, 2}), 1.0f, 2000, 0).has_value()) << "float";
  EXPECT_FALSE(DecodeWav(Wav(1, 3, 48000, 16, {1, 2, 3}), 1.0f, 2000, 0).has_value()) << "3 channels";
  EXPECT_FALSE(DecodeWav(Wav(1, 1, 48000, 16, {}), 1.0f, 2000, 0).has_value()) << "no samples";
}

double Loudness(const Clip& clip)
{
  const std::size_t window = clip.rate / 10;
  double most = 0.0;
  for (std::size_t start = 0; start + window <= clip.samples.size() / 2; start += window / 4)
  {
    double sum = 0.0;
    for (std::size_t k = start * 2; k < (start + window) * 2; ++k)
      sum += static_cast<double>(clip.samples[k]) * clip.samples[k];
    most = std::max(most, sum / static_cast<double>(window * 2));
  }
  return std::sqrt(most);
}

TEST(AchievementSound, TidyTakesTheSilenceAndEvensTheLoudness)
{
  for (const double level : {500.0, 8000.0, 30000.0})
  {
    Clip clip{48000, std::vector<int16_t>(48000 * 2)};  // a second of nothing
    for (int f = 0; f < 48000 * 4; ++f)
    {
      const auto v = static_cast<int16_t>(level * std::sin(f * 0.06));
      clip.samples.push_back(v);
      clip.samples.push_back(v);
    }
    const Clip tidy = Tidy(clip, 2000, 200);
    EXPECT_EQ(tidy.samples.size() / 2, 96000u);
    EXPECT_NEAR(Loudness(tidy), 0.18 * 32768, 150) << level;
    EXPECT_LT(std::abs(tidy.samples[tidy.samples.size() - 2]), 200);
    EXPECT_GT(*std::max_element(tidy.samples.begin(), tidy.samples.begin() + 960), 1000) << level;
  }
  EXPECT_TRUE(Tidy({48000, {}}, 2000, 200).samples.empty());
  EXPECT_EQ(Tidy({48000, {0, 0, 0, 0}}, 2000, 200).samples.size(), 4u);
}

// Without this, a file that does not decode would be the chime and nobody would know.
// BOTOVR_SOUNDS: a user folder with the downloaded ones, by hand.
TEST(AchievementSound, TheUnlockSoundsDecode)
{
  const char* const own = std::getenv("BOTOVR_SOUNDS");
  const std::string before = File::GetUserPath(D_USER_IDX);
  if (own)
    File::SetUserPath(D_USER_IDX, own);
  for (int i = 0; i < VR::UI::NUM_UNLOCK_SOUNDS; ++i)
  {
    const auto& info = VR::UI::GetUnlockSounds()[i];
    const auto sound = VR::UI::ToUnlockSound(i);
    const std::string path = VR::UI::GetUnlockSoundPath(sound);
    EXPECT_EQ(path.empty(), info.file == nullptr) << info.name;
    EXPECT_EQ(info.url == nullptr, info.sha1 == nullptr) << info.name;
    if (path.empty() || sound == VR::UI::UnlockSound::Custom || (info.url && !own))
      continue;
    std::string bytes;
    ASSERT_TRUE(File::ReadFileToString(path, bytes)) << path;
    auto clip = DecodeWav({bytes.begin(), bytes.end()}, 1.0f, 10000, 0);
    ASSERT_TRUE(clip.has_value()) << path;
    clip = Tidy(std::move(*clip), 6000, 200);
    const double seconds = static_cast<double>(clip->samples.size()) / 2 / clip->rate;
    EXPECT_GT(seconds, 0.15) << path;
    EXPECT_LE(seconds, 6.0) << path;
    EXPECT_GT(Loudness(*clip), 2000) << path;
    EXPECT_LT(Loudness(*clip), 7000) << path;
  }
  File::SetUserPath(D_USER_IDX, before);
}

TEST(AchievementSound, VolumeIsClampedAndOnByDefault)
{
  EXPECT_TRUE(IsEnabled());
  SetVolume(2.0f);
  EXPECT_FLOAT_EQ(Volume(), 1.0f);
  SetVolume(-1.0f);
  EXPECT_FLOAT_EQ(Volume(), 0.0f);
  SetVolume(0.5f);
  EXPECT_FLOAT_EQ(Volume(), 0.5f);
}

TEST(AchievementSound, PlayingNeverBlocksTheCaller)
{
  SetEnabled(true);
  const auto start = std::chrono::steady_clock::now();
  Prepare("");  // the built-in chime, loaded on the thread
  for (int i = 0; i < 50; ++i)
  {
    PlayUnlock();
  }
  Prepare("/nonexistent/unlock.wav");  // unreadable: the built-in chime
  const auto took = std::chrono::steady_clock::now() - start;
  EXPECT_LT(std::chrono::duration_cast<std::chrono::milliseconds>(took).count(), 500);

  SetEnabled(false);
  EXPECT_FALSE(IsEnabled());
  PlayUnlock();  // nothing when off
  SetEnabled(true);
  Shutdown();
  Shutdown();  // and twice is fine
}
