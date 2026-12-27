// Copyright 2026 Boto VR
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <cstddef>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

#include "Common/CommonTypes.h"

namespace WiiU
{
// One sound out of the TV's and the GamePad's. Most games play the same on both, some louder on one of
// them, and a few have sounds that only the GamePad makes. What the GamePad has of the TV's sound is
// taken out of it, and the rest is added to the TV's.
//
// Some send the GamePad's earlier, as a TV is late with its own: Nintendo Land by 66 ms. From one place
// that is an echo, so the two are lined up first.
class SoundMix
{
public:
  using Output = std::function<void(const s16* samples, size_t frames)>;

  explicit SoundMix(Output output) : m_output(std::move(output)) {}

  // Stereo. The two have blocks of the same length, in turns. One thread.
  void PushTV(const s16* samples, size_t frames);
  void PushGamePad(const s16* samples, size_t frames);

  // By how many frames the GamePad has the TV's sound later, or earlier (below 0).
  int GetLag() const { return m_lag; }

private:
  struct Channel
  {
    // Lately: the TV's sound squared, the GamePad's, and the two multiplied.
    double tv = 0.0;
    double gamepad = 0.0;
    double both = 0.0;
    // How loud the GamePad has the TV's sound.
    float copy = 0.0f;
  };

  // The search for the lag, a few steps with each block.
  struct Search
  {
    std::vector<float> tv, gamepad;  // mono, at SEARCH_RATE
    std::vector<double> tv_energy;   // up to each sample
    double gamepad_energy = 0.0;
    int next = 0;  // the step
    int best = 0;
    double best_alike = 0.0;
    double lag_alike = 0.0;  // of m_lag
    size_t frames_since = 0;
    std::optional<int> found;  // the time before
  };

  void Mix();
  void Remember(const std::vector<s16>& tv, const std::vector<s16>& gamepad);
  void MixBlock(size_t frames);
  void SearchLag(size_t frames);
  void SetLag(int lag);
  int Refine(int lag) const;
  // How alike the two were at a lag, of all channels at full rate.
  double GetAlike(int lag, size_t frames) const;

  Output m_output;
  std::vector<s16> m_tv, m_gamepad;
  std::vector<s16> m_mixed;
  // What was, up to and with the block that is mixed.
  std::vector<s16> m_past_tv, m_past_gamepad;
  std::array<Channel, 2> m_channels{};
  int m_lag = 0;
  // The lag before, while the sound goes over from it in one block.
  std::optional<int> m_old_lag;
  std::array<float, 2> m_old_copy{};
  Search m_search;
};
}  // namespace WiiU
