// Copyright 2026 Boto VR contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <algorithm>
#include <cstddef>
#include <map>
#include <utility>
#include <vector>

#include "Common/CommonTypes.h"

// Which RetroAchievements challenges show their badge now: each for a few seconds when it starts. A
// challenge can stay open for hours, and some end and start again many times a minute.
class ChallengeBadges
{
public:
  static constexpr s64 SHOW_NS = 5'000'000'000;
  // The last part of it.
  static constexpr s64 FADE_NS = 300'000'000;
  // One that ended for less than this isn't shown again.
  static constexpr s64 AGAIN_NS = 30'000'000'000;

  struct Badge
  {
    u32 id = 0;
    float alpha = 1.0f;

    bool operator==(const Badge&) const = default;
  };

  // Another game, or none.
  void Reset() { m_seen.clear(); }

  // `active`: the ids of the challenges under way. `now_ns`: a clock that only goes forward.
  // In the order they started, at most `most`: the newest.
  template <typename Ids>
  std::vector<Badge> Update(const Ids& active, s64 now_ns, std::size_t most)
  {
    for (const u32 id : active)
    {
      const auto [seen, is_new] = m_seen.try_emplace(id, Seen{now_ns, now_ns});
      if (!is_new && now_ns - seen->second.last_ns >= AGAIN_NS)
        seen->second.start_ns = now_ns;
      seen->second.last_ns = now_ns;
    }

    std::vector<std::pair<s64, u32>> showing;
    for (const auto& [id, seen] : m_seen)
    {
      if (seen.last_ns == now_ns && now_ns - seen.start_ns < SHOW_NS)
        showing.emplace_back(seen.start_ns, id);
    }
    std::ranges::sort(showing);
    if (showing.size() > most)
      showing.erase(showing.begin(), showing.end() - static_cast<std::ptrdiff_t>(most));

    std::vector<Badge> badges;
    for (const auto& [start_ns, id] : showing)
    {
      const s64 left = SHOW_NS - (now_ns - start_ns);
      badges.push_back(
          {id, std::min(static_cast<float>(left) / static_cast<float>(FADE_NS), 1.0f)});
    }
    return badges;
  }

private:
  struct Seen
  {
    s64 start_ns;
    s64 last_ns;
  };
  std::map<u32, Seen> m_seen;
};
