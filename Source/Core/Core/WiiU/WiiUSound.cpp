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
// For the exact lag.
constexpr size_t EXACT = 36000;
constexpr double MORE_EXACT = 0.02;

constexpr size_t PAST = std::max<size_t>(SEARCH_SAMPLES * SEARCH_STEP,
                                         EXACT + 2 * (LONGEST_LAG + SEARCH_STEP));

// How much of each of the first `count` sounds is in the last one, so that the least of it is left. No
// less than nothing. All 0 when that explains little of it.
template <size_t N>
std::array<float, N - 1> GetCopies(const std::array<std::array<double, N>, N>& products, size_t count)
{
  const size_t whole = N - 1;
  std::array<bool, N> used{};
  std::fill_n(used.begin(), count, true);
  std::array<double, N> copies{};
  for (;;)
  {
    // Gauss-Jordan. A silent sound's row is left out.
    auto m = products;
    copies = {};
    std::array<bool, N> solved{};
    for (size_t i = 0; i < count; ++i)
    {
      if (!used[i] || m[i][i] <= products[i][i] * 1e-3 + 1.0)
        continue;
      solved[i] = true;
      const double pivot = m[i][i];
      for (size_t c = 0; c < N; ++c)
        m[i][c] /= pivot;
      for (size_t r = 0; r < count; ++r)
      {
        if (r == i || !used[r])
          continue;
        const double factor = m[r][i];
        for (size_t c = 0; c < N; ++c)
          m[r][c] -= factor * m[i][c];
      }
    }
    size_t least = count;
    for (size_t i = 0; i < count; ++i)
    {
      if (!solved[i])
        continue;
      copies[i] = m[i][whole];
      if (copies[i] < 0.0 && (least == count || copies[i] < copies[least]))
        least = i;
    }
    if (least == count)
      break;
    used[least] = false;
  }

  double explained = 0.0;
  for (size_t i = 0; i < count; ++i)
    explained += copies[i] * products[i][whole];
  std::array<float, N - 1> result{};
  if (explained > ALIKE * products[whole][whole])
  {
    for (size_t i = 0; i < count; ++i)
      result[i] = std::min(static_cast<float>(copies[i]), LOUDEST_COPY);
  }
  return result;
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
  SearchLags(frames);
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

void SoundMix::Multiply(size_t frames, double keep)
{
  // The first sample of each, two apart from the next.
  std::array<const s16*, MOST_COPIES> tv_sounds{};
  const s16* const tv = m_past_tv.data() + m_past_tv.size() - frames * 2;
  for (size_t i = 0; i < m_lags.size() * 2; ++i)
    tv_sounds[i] = tv - (m_delay + m_lags[i / 2]) * 2 + i % 2;
  const s16* const gamepad =
      m_past_gamepad.data() + m_past_gamepad.size() - (frames + static_cast<size_t>(m_delay)) * 2;
  const auto multiply = [frames](const s16* a, const s16* b) {
    s64 sum = 0;
    for (size_t i = 0; i < frames * 2; i += 2)
      sum += static_cast<s32>(a[i]) * b[i];
    return static_cast<double>(sum);
  };

  for (auto& channel : m_channels)
  {
    for (auto& row : channel.products)
    {
      for (double& product : row)
        product *= keep;
    }
  }
  for (size_t a = 0; a < m_lags.size() * 2; ++a)
  {
    for (size_t b = a; b < m_lags.size() * 2; ++b)
    {
      const double product = multiply(tv_sounds[a], tv_sounds[b]);
      for (Channel& channel : m_channels)
      {
        channel.products[a][b] += product;
        channel.products[b][a] = channel.products[a][b];
      }
    }
    for (size_t c = 0; c < m_channels.size(); ++c)
    {
      auto& products = m_channels[c].products;
      products[a][MOST_COPIES] += multiply(tv_sounds[a], gamepad + c);
      products[MOST_COPIES][a] = products[a][MOST_COPIES];
    }
  }
  for (size_t c = 0; c < m_channels.size(); ++c)
    m_channels[c].products[MOST_COPIES][MOST_COPIES] += multiply(gamepad + c, gamepad + c);
}

void SoundMix::GetOwn(size_t frames, bool with_new_copies, std::vector<float>* own)
{
  own->resize(frames * 2);
  const s16* const tv = m_past_tv.data() + m_past_tv.size() - frames * 2;
  const s16* const gamepad =
      m_past_gamepad.data() + m_past_gamepad.size() - (frames + static_cast<size_t>(m_delay)) * 2;
  std::copy_n(gamepad, frames * 2, own->begin());
  for (size_t c = 0; c < m_channels.size(); ++c)
  {
    Channel& channel = m_channels[c];
    const auto copies =
        with_new_copies ? GetCopies(channel.products, m_lags.size() * 2) : channel.copies;
    for (size_t copy = 0; copy < m_lags.size() * 2; ++copy)
    {
      const s16* const from = tv - (m_delay + m_lags[copy / 2]) * 2 + copy % 2;
      // Over the block: a step would be heard.
      const float step = (copies[copy] - channel.copies[copy]) / static_cast<float>(frames);
      float now = channel.copies[copy];
      if (now == 0.0f && step == 0.0f)
        continue;
      for (size_t i = 0; i < frames * 2; i += 2)
      {
        now += step;
        (*own)[i + c] -= now * static_cast<float>(from[i]);
      }
    }
    channel.copies = copies;
  }
}

void SoundMix::MixBlock(size_t frames)
{
  Multiply(frames, KEEP);
  GetOwn(frames, !m_has_new_lag, &m_own);
  if (std::exchange(m_has_new_lag, false))
  {
    const auto swap = [this] {
      std::swap(m_channels, m_old_channels);
      std::swap(m_lags, m_old_lags);
      std::swap(m_delay, m_old_delay);
    };
    swap();
    GetOwn(frames, false, &m_old_own);
    swap();
    for (size_t i = 0; i < m_own.size(); ++i)
    {
      const float share = static_cast<float>(i / 2 + 1) / static_cast<float>(frames);
      m_own[i] = m_old_own[i] + (m_own[i] - m_old_own[i]) * share;
    }
  }

  // The TV's own sound never waits.
  m_mixed.resize(frames * 2);
  const s16* const tv = m_past_tv.data() + m_past_tv.size() - frames * 2;
  for (size_t i = 0; i < m_mixed.size(); ++i)
  {
    m_mixed[i] = static_cast<s16>(
        std::lround(std::clamp(static_cast<float>(tv[i]) + m_own[i], -32768.0f, 32767.0f)));
  }
}

void SoundMix::SearchLags(size_t frames)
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
    s.best_alike = s.known_alike = 0.0;
    return;
  }

  constexpr double QUIET_ENERGY = QUIET * QUIET * SEARCH_WINDOW;
  const auto is_known = [this](int step) {
    return std::ranges::any_of(m_lags, [step](int lag) {
      return std::abs(lag - step * SEARCH_STEP) < 2 * SEARCH_STEP;
    });
  };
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
    if (is_known(s.next))
      s.known_alike = std::max(s.known_alike, alike);
  }
  if (s.next <= SEARCH_LAGS && s.gamepad_energy > QUIET_ENERGY)
    return;

  // Two searches have to agree: a tune can be like itself a beat later.
  std::optional<int> found;
  if (s.best_alike > ALIKE_LAG && s.best_alike > s.known_alike + BETTER_LAG)
    found = s.best;
  if (found && s.found && std::abs(*found - *s.found) <= 1)
    AddLag(Refine(*found * SEARCH_STEP));
  else if (s.best_alike > ALIKE_LAG)
    Correct(s.best * SEARCH_STEP);
  s.found = found;
  s.tv.clear();
}

double SoundMix::GetAlike(int lag, size_t frames) const
{
  const s16* const tv = m_past_tv.data() + m_past_tv.size() - (frames + std::max(lag, 0)) * 2;
  const s16* const gamepad =
      m_past_gamepad.data() + m_past_gamepad.size() - (frames + std::max(-lag, 0)) * 2;
  // Whole numbers, which the compiler does several at a time: Refine() does this 17 times over
  // 0.75 s of sound in one go.
  const auto multiply = [frames](const s16* x, const s16* y) {
    s64 sum = 0;
    for (size_t i = 0; i < frames * 2; ++i)
      sum += static_cast<s32>(x[i]) * y[i];
    return static_cast<double>(sum);
  };
  return multiply(tv, gamepad) / std::sqrt(multiply(tv, tv) * multiply(gamepad, gamepad) + 1.0);
}

int SoundMix::Refine(int lag) const
{
  int best = lag;
  double best_alike = -1.0;
  for (int at = std::max(lag - SEARCH_STEP, -LONGEST_LAG);
       at <= std::min(lag + SEARCH_STEP, LONGEST_LAG); ++at)
  {
    if (const double alike = GetAlike(at, EXACT); alike > best_alike)
    {
      best_alike = alike;
      best = at;
    }
  }
  return best;
}

// One that is known was perhaps found where little told it from its neighbours.
void SoundMix::Correct(int about)
{
  const auto lag = std::ranges::find_if(m_lags, [about](int known) {
    return known != 0 && std::abs(known - about) < 2 * SEARCH_STEP;
  });
  if (lag == m_lags.end())
    return;
  const int better = Refine(about);
  if (better == *lag || GetAlike(better, EXACT) < GetAlike(*lag, EXACT) + MORE_EXACT)
    return;
  KeepOld();
  *lag = better;
  StartLags();
}

void SoundMix::AddLag(int lag)
{
  if (std::ranges::find(m_lags, lag) != m_lags.end())
    return;
  KeepOld();
  // The one found first goes. 0 stays.
  if (m_lags.size() == MOST_LAGS)
    m_lags.erase(m_lags.begin() + 1);
  m_lags.push_back(lag);
  StartLags();
}

void SoundMix::KeepOld()
{
  m_old_channels = m_channels;
  m_old_lags = m_lags;
  m_old_delay = m_delay;
  m_has_new_lag = true;
}

void SoundMix::StartLags()
{
  // It only grows: each change is heard in the GamePad's own sounds.
  m_delay = std::max(m_delay, -*std::ranges::min_element(m_lags));

  // As if it had been so all the time.
  Multiply(RECENT, 0.0);
  for (Channel& channel : m_channels)
    channel.copies = GetCopies(channel.products, m_lags.size() * 2);
}
}  // namespace WiiU
