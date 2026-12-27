// Copyright 2026 Boto VR
// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/WiiU/WiiUSound.h"

#include <algorithm>
#include <cmath>

namespace WiiU
{
void SoundMix::PushTV(const s16* samples, size_t frames)
{
  // The GamePad had nothing with the last one.
  if (!m_tv.empty())
    m_output(m_tv.data(), m_tv.size() / 2);
  m_tv.assign(samples, samples + frames * 2);
  Mix();
}

void SoundMix::PushGamePad(const s16* samples, size_t frames)
{
  m_gamepad.assign(samples, samples + frames * 2);
  Mix();
}

void SoundMix::Mix()
{
  if (m_tv.empty() || m_gamepad.empty())
    return;
  if (m_tv.size() != m_gamepad.size())
  {
    m_output(m_tv.data(), m_tv.size() / 2);
    m_tv.clear();
    m_gamepad.clear();
    return;
  }

  // Of what was: a quarter of a second at blocks of 12 ms.
  constexpr double KEEP = 0.95;
  // From this much alike on it is the TV's sound: the square of the correlation.
  constexpr double ALIKE = 0.25;
  constexpr float LOUDEST_COPY = 8.0f;

  const size_t frames = m_tv.size() / 2;
  m_mixed.resize(m_tv.size());
  for (size_t c = 0; c < m_channels.size(); ++c)
  {
    Channel& channel = m_channels[c];
    double tv = 0.0, gamepad = 0.0, both = 0.0;
    for (size_t i = c; i < m_tv.size(); i += 2)
    {
      const double a = m_tv[i], b = m_gamepad[i];
      tv += a * a;
      gamepad += b * b;
      both += a * b;
    }
    channel.tv = channel.tv * KEEP + tv;
    channel.gamepad = channel.gamepad * KEEP + gamepad;
    channel.both = channel.both * KEEP + both;

    const bool alike = channel.both > 0.0 &&
                       channel.both * channel.both > ALIKE * channel.tv * channel.gamepad;
    const float copy =
        alike ? std::min(static_cast<float>(channel.both / channel.tv), LOUDEST_COPY) : 0.0f;
    // Over the block: a step would be heard.
    const float step = (copy - channel.copy) / static_cast<float>(frames);
    float now = channel.copy;
    for (size_t i = c; i < m_tv.size(); i += 2)
    {
      now += step;
      const float own = static_cast<float>(m_gamepad[i]) - now * static_cast<float>(m_tv[i]);
      m_mixed[i] = static_cast<s16>(
          std::lround(std::clamp(static_cast<float>(m_tv[i]) + own, -32768.0f, 32767.0f)));
    }
    channel.copy = copy;
  }
  m_tv.clear();
  m_gamepad.clear();
  m_output(m_mixed.data(), frames);
}
}  // namespace WiiU
