// Copyright 2026 Boto VR
// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/WiiU/WiiUSound.h"

#include <algorithm>
#include <cmath>

namespace WiiU
{
namespace
{
// Of what was: a quarter of a second at blocks of 12 ms.
constexpr double KEEP = 0.95;
// From this much alike on it is the TV's sound: the square of the correlation.
constexpr double ALIKE = 0.25;
constexpr float LOUDEST_COPY = 8.0f;

// 100 ms at 48 kHz.
constexpr int LONGEST_LAG = 4800;
// The search is at 6 kHz over a second.
constexpr int SEARCH_STEP = 8;
constexpr int SEARCH_LAGS = LONGEST_LAG / SEARCH_STEP;
constexpr int SEARCH_WINDOW = 6000;
constexpr size_t SEARCH_SAMPLES = SEARCH_WINDOW + 2 * SEARCH_LAGS;
constexpr int SEARCH_LAGS_PER_BLOCK = 40;
constexpr size_t SEARCH_EVERY = 12000;
// Quieter than this there is nothing to hear.
constexpr double QUIET = 30.0;
// Another lag has to be this alike, and by so much more than the one that is.
constexpr double ALIKE_LAG = 0.5;
constexpr double BETTER_LAG = 0.1;
// For the gain right after a change, and for the last frames of a lag.
constexpr size_t RECENT = 12000;

constexpr size_t PAST = std::max<size_t>(SEARCH_SAMPLES * SEARCH_STEP,
                                         RECENT + 2 * (LONGEST_LAG + SEARCH_STEP));

float GetCopy(double tv, double gamepad, double both)
{
  if (both <= 0.0 || both * both <= ALIKE * tv * gamepad)
    return 0.0f;
  return std::min(static_cast<float>(both / tv), LOUDEST_COPY);
}
}  // namespace

void SoundMix::PushTV(const s16* samples, size_t frames)
{
  // The GamePad had nothing with the last one.
  if (!m_tv.empty())
  {
    m_output(m_tv.data(), m_tv.size() / 2);
    m_gamepad.assign(m_tv.size(), 0);
    Remember(m_tv, m_gamepad);
    m_gamepad.clear();
  }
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

  const size_t frames = m_tv.size() / 2;
  Remember(m_tv, m_gamepad);
  MixBlock(frames);
  m_tv.clear();
  m_gamepad.clear();
  m_output(m_mixed.data(), frames);
  SearchLag(frames);
}

void SoundMix::Remember(const std::vector<s16>& tv, const std::vector<s16>& gamepad)
{
  // Room for both to be looked up without a check from the start on.
  if (m_past_tv.empty())
  {
    m_past_tv.resize(PAST * 2);
    m_past_gamepad.resize(PAST * 2);
  }
  for (auto [past, now] : {std::pair(&m_past_tv, &tv), std::pair(&m_past_gamepad, &gamepad)})
  {
    past->insert(past->end(), now->begin(), now->end());
    // Not with every block.
    if (past->size() > PAST * 4)
      past->erase(past->begin(), past->end() - PAST * 2);
  }
}

void SoundMix::MixBlock(size_t frames)
{
  m_mixed.resize(frames * 2);
  const auto start = static_cast<std::ptrdiff_t>(m_past_tv.size() - frames * 2);
  // The one that is early waits for the other. The TV's own sound never does.
  const auto get_tv = [&](int lag, size_t i) {
    return static_cast<float>(
        m_past_tv[static_cast<size_t>(start - 2 * std::max(lag, 0)) + i]);
  };
  const auto get_gamepad = [&](int lag, size_t i) {
    return static_cast<float>(
        m_past_gamepad[static_cast<size_t>(start - 2 * std::max(-lag, 0)) + i]);
  };

  for (size_t c = 0; c < m_channels.size(); ++c)
  {
    Channel& channel = m_channels[c];
    double tv = 0.0, gamepad = 0.0, both = 0.0;
    for (size_t i = c; i < frames * 2; i += 2)
    {
      const double a = get_tv(m_lag, i), b = get_gamepad(m_lag, i);
      tv += a * a;
      gamepad += b * b;
      both += a * b;
    }
    channel.tv = channel.tv * KEEP + tv;
    channel.gamepad = channel.gamepad * KEEP + gamepad;
    channel.both = channel.both * KEEP + both;

    const float copy = GetCopy(channel.tv, channel.gamepad, channel.both);
    // Over the block: a step would be heard.
    const float step = (copy - channel.copy) / static_cast<float>(frames);
    const float over = 1.0f / static_cast<float>(frames);
    float now = channel.copy, share = 0.0f;
    for (size_t i = c; i < frames * 2; i += 2)
    {
      now += step;
      float own = get_gamepad(m_lag, i) - now * get_tv(m_lag, i);
      if (m_old_lag)
      {
        share += over;
        const float old = get_gamepad(*m_old_lag, i) - m_old_copy[c] * get_tv(*m_old_lag, i);
        own = old + (own - old) * share;
      }
      m_mixed[i] = static_cast<s16>(std::lround(
          std::clamp(static_cast<float>(m_past_tv[static_cast<size_t>(start) + i]) + own,
                     -32768.0f, 32767.0f)));
    }
    channel.copy = copy;
  }
  m_old_lag.reset();
}

void SoundMix::SearchLag(size_t frames)
{
  Search& s = m_search;
  s.frames_since += frames;
  if (s.tv.empty())
  {
    if (s.frames_since < SEARCH_EVERY)
      return;
    s.frames_since = 0;
    s.tv.resize(SEARCH_SAMPLES);
    s.gamepad.resize(SEARCH_SAMPLES);
    s.tv_energy.assign(SEARCH_SAMPLES + 1, 0.0);
    s.gamepad_energy = 0.0;
    for (auto [mono, past] :
         {std::pair(&s.tv, &m_past_tv), std::pair(&s.gamepad, &m_past_gamepad)})
    {
      const s16* from = past->data() + past->size() - SEARCH_SAMPLES * SEARCH_STEP * 2;
      for (float& sample : *mono)
      {
        int sum = 0;
        for (int i = 0; i < SEARCH_STEP * 2; ++i)
          sum += from[i];
        from += SEARCH_STEP * 2;
        sample = static_cast<float>(sum) / (SEARCH_STEP * 2);
      }
    }
    for (size_t i = 0; i < SEARCH_SAMPLES; ++i)
      s.tv_energy[i + 1] = s.tv_energy[i] + static_cast<double>(s.tv[i]) * s.tv[i];
    for (int i = SEARCH_LAGS; i < SEARCH_LAGS + SEARCH_WINDOW; ++i)
      s.gamepad_energy += static_cast<double>(s.gamepad[i]) * s.gamepad[i];
    s.next = -SEARCH_LAGS;
    s.best = 0;
    s.best_alike = s.lag_alike = 0.0;
    return;
  }

  constexpr double QUIET_ENERGY = QUIET * QUIET * SEARCH_WINDOW;
  const int current = static_cast<int>(std::lround(static_cast<double>(m_lag) / SEARCH_STEP));
  const int end = std::min(s.next + SEARCH_LAGS_PER_BLOCK, SEARCH_LAGS + 1);
  for (; s.next < end && s.gamepad_energy > QUIET_ENERGY; ++s.next)
  {
    const float* const gamepad = s.gamepad.data() + SEARCH_LAGS;
    const float* const tv = gamepad - s.gamepad.data() + s.tv.data() - s.next;
    const auto first = static_cast<size_t>(tv - s.tv.data());
    const double tv_energy = s.tv_energy[first + SEARCH_WINDOW] - s.tv_energy[first];
    if (tv_energy <= QUIET_ENERGY)
      continue;
    float both = 0.0f;
    for (int i = 0; i < SEARCH_WINDOW; ++i)
      both += gamepad[i] * tv[i];
    const double alike = both / std::sqrt(tv_energy * s.gamepad_energy);
    if (alike > s.best_alike)
    {
      s.best_alike = alike;
      s.best = s.next;
    }
    if (std::abs(s.next - current) <= 1)
      s.lag_alike = std::max(s.lag_alike, alike);
  }
  if (s.next <= SEARCH_LAGS && s.gamepad_energy > QUIET_ENERGY)
    return;

  // Two searches have to agree: a tune can be like itself a beat later.
  std::optional<int> found;
  if (s.best_alike > ALIKE_LAG && s.best_alike > s.lag_alike + BETTER_LAG)
    found = s.best;
  if (found && s.found && std::abs(*found - *s.found) <= 1)
    SetLag(Refine(*found * SEARCH_STEP));
  s.found = found;
  s.tv.clear();
}

double SoundMix::GetAlike(int lag, size_t frames) const
{
  const s16* const tv = m_past_tv.data() + m_past_tv.size() - (frames + std::max(lag, 0)) * 2;
  const s16* const gamepad =
      m_past_gamepad.data() + m_past_gamepad.size() - (frames + std::max(-lag, 0)) * 2;
  double a = 0.0, b = 0.0, both = 0.0;
  for (size_t i = 0; i < frames * 2; ++i)
  {
    a += static_cast<double>(tv[i]) * tv[i];
    b += static_cast<double>(gamepad[i]) * gamepad[i];
    both += static_cast<double>(tv[i]) * gamepad[i];
  }
  return both / std::sqrt(a * b + 1.0);
}

int SoundMix::Refine(int lag) const
{
  int best = lag;
  double best_alike = -1.0;
  for (int at = std::max(lag - SEARCH_STEP, -LONGEST_LAG);
       at <= std::min(lag + SEARCH_STEP, LONGEST_LAG); ++at)
  {
    if (const double alike = GetAlike(at, RECENT); alike > best_alike)
    {
      best_alike = alike;
      best = at;
    }
  }
  return best;
}

void SoundMix::SetLag(int lag)
{
  if (lag == m_lag)
    return;
  m_old_lag = m_lag;
  m_lag = lag;
  for (size_t c = 0; c < m_channels.size(); ++c)
  {
    Channel& channel = m_channels[c];
    m_old_copy[c] = channel.copy;
    // As if it had been so all the time.
    const s16* const tv = m_past_tv.data() + m_past_tv.size() - (RECENT + std::max(lag, 0)) * 2;
    const s16* const gamepad =
        m_past_gamepad.data() + m_past_gamepad.size() - (RECENT + std::max(-lag, 0)) * 2;
    channel = {};
    for (size_t i = c; i < RECENT * 2; i += 2)
    {
      channel.tv += static_cast<double>(tv[i]) * tv[i];
      channel.gamepad += static_cast<double>(gamepad[i]) * gamepad[i];
      channel.both += static_cast<double>(tv[i]) * gamepad[i];
    }
    channel.copy = GetCopy(channel.tv, channel.gamepad, channel.both);
  }
}
}  // namespace WiiU
