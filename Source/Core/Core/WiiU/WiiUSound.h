// Copyright 2026 Boto VR
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <cstddef>
#include <functional>
#include <vector>

#include "Common/CommonTypes.h"

namespace WiiU
{
// One sound out of the TV's and the GamePad's. Most games play the same on both, some louder on one of
// them, and a few have sounds that only the GamePad makes. What the GamePad has of the TV's sound is
// taken out of it, and the rest is added to the TV's.
class SoundMix
{
public:
  using Output = std::function<void(const s16* samples, size_t frames)>;

  explicit SoundMix(Output output) : m_output(std::move(output)) {}

  // Stereo. The two have blocks of the same length, in turns. One thread.
  void PushTV(const s16* samples, size_t frames);
  void PushGamePad(const s16* samples, size_t frames);

private:
  void Mix();

  struct Channel
  {
    // Lately: the TV's sound squared, the GamePad's, and the two multiplied.
    double tv = 0.0;
    double gamepad = 0.0;
    double both = 0.0;
    // How loud the GamePad has the TV's sound.
    float copy = 0.0f;
  };

  Output m_output;
  std::vector<s16> m_tv, m_gamepad;
  std::vector<s16> m_mixed;
  std::array<Channel, 2> m_channels{};
};
}  // namespace WiiU
