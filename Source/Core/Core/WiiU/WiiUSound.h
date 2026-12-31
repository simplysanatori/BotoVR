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
// Some send the GamePad's earlier, as a TV is late with its own: Nintendo Land some sounds by 66 ms and
// others not at all. From one place that is an echo. So the GamePad's waits for the TV's, and what it
// has of the TV's is looked for at each of these times.
class SoundMix
{
public:
  using Output = std::function<void(const s16* samples, size_t frames)>;

  explicit SoundMix(Output output) : m_output(std::move(output)) {}

  // Stereo. The two have blocks of the same length, in turns. One thread.
  void PushTV(const s16* samples, size_t frames);
  void PushGamePad(const s16* samples, size_t frames);

  // By how many frames the GamePad has the TV's sound later, or earlier (below 0). 0 is always one.
  const std::vector<int>& GetLags() const { return m_lags; }

private:
  static constexpr size_t MOST_LAGS = 4;
  // Left and right at each lag, as the GamePad's can be the two in one.
  static constexpr size_t MOST_COPIES = MOST_LAGS * 2;

  // One of the GamePad's.
  struct Channel
  {
    // Lately: the TV's sounds and, as the last one, the GamePad's, multiplied with each other.
    std::array<std::array<double, MOST_COPIES + 1>, MOST_COPIES + 1> products{};
    // How loud the GamePad has each of the TV's.
    std::array<float, MOST_COPIES> copies{};
  };

  // The search for the lags, a few steps with each block.
  struct Search
  {
    std::vector<float> tv, gamepad;  // mono, at SEARCH_RATE
    std::vector<double> tv_energy;   // up to each sample
    double gamepad_energy = 0.0;
    int next = 0;  // the step
    int best = 0;
    double best_alike = 0.0;
    double known_alike = 0.0;  // the most of m_lags
    size_t frames_since = 0;
    std::optional<int> found;  // the time before
  };

  void Mix();
  void Remember(const std::vector<s16>& tv, const std::vector<s16>& gamepad);
  void MixBlock(size_t frames);
  // The last frames into m_channels.
  void Multiply(size_t frames, double keep);
  // What the GamePad has on its own, of the last frames.
  void GetOwn(size_t frames, bool with_new_copies, std::vector<float>* own);
  void SearchLags(size_t frames);
  void AddLag(int lag);
  void Correct(int about);
  void KeepOld();
  void StartLags();
  int Refine(int lag) const;
  // How alike the two were at a lag, of all channels at full rate.
  double GetAlike(int lag, size_t frames) const;

  Output m_output;
  std::vector<s16> m_tv, m_gamepad;
  std::vector<s16> m_mixed;
  // What was, up to and with the block that is mixed.
  std::vector<s16> m_past_tv, m_past_gamepad;
  std::array<Channel, 2> m_channels{};
  std::vector<int> m_lags{0};
  int m_delay = 0;  // of the GamePad's
  // The sound goes over from the state before a new lag in one block.
  std::vector<float> m_own, m_old_own;
  bool m_has_new_lag = false;
  std::array<Channel, 2> m_old_channels{};
  std::vector<int> m_old_lags;
  int m_old_delay = 0;
  Search m_search;
};
}  // namespace WiiU
