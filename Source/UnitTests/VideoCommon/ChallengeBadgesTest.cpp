// Copyright 2026 Boto VR contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#include <vector>

#include <gtest/gtest.h>

#include "VideoCommon/ChallengeBadges.h"

namespace
{
constexpr s64 S = 1'000'000'000;
using Ids = std::vector<u32>;

Ids Shown(ChallengeBadges* badges, const Ids& active, s64 now_ns, std::size_t most = 5)
{
  Ids ids;
  for (const ChallengeBadges::Badge& badge : badges->Update(active, now_ns, most))
    ids.push_back(badge.id);
  return ids;
}
}  // namespace

TEST(ChallengeBadges, ShowsForAWhileAndFades)
{
  ChallengeBadges badges;
  EXPECT_EQ(badges.Update(Ids{7}, 0, 5), (std::vector<ChallengeBadges::Badge>{{7, 1.0f}}));
  EXPECT_EQ(badges.Update(Ids{7}, 4 * S, 5), (std::vector<ChallengeBadges::Badge>{{7, 1.0f}}));
  const auto fading = badges.Update(Ids{7}, 5 * S - ChallengeBadges::FADE_NS / 2, 5);
  ASSERT_EQ(fading.size(), 1u);
  EXPECT_NEAR(fading[0].alpha, 0.5f, 0.01f);
  // Still under way, for an hour.
  for (s64 t = 5; t < 3600; t += 5)
    EXPECT_TRUE(Shown(&badges, {7}, t * S).empty()) << t;
}

TEST(ChallengeBadges, ANewOneShowsAlone)
{
  ChallengeBadges badges;
  Shown(&badges, {1, 2}, 0);
  EXPECT_EQ(Shown(&badges, {1, 2, 3}, 10 * S), Ids{3});
}

TEST(ChallengeBadges, GoesWhenTheChallengeEnds)
{
  ChallengeBadges badges;
  EXPECT_EQ(Shown(&badges, {1}, 0), Ids{1});
  EXPECT_TRUE(Shown(&badges, {}, S).empty());
}

TEST(ChallengeBadges, OneThatFlickersIsNotShownAgain)
{
  ChallengeBadges badges;
  // On and off, once a second.
  for (s64 t = 0; t < 120; ++t)
    EXPECT_EQ(Shown(&badges, t % 2 ? Ids{} : Ids{1}, t * S).empty(), t % 2 || t >= 5) << t;
  // Gone for longer: a new try.
  EXPECT_EQ(Shown(&badges, {1}, 200 * S), Ids{1});
}

TEST(ChallengeBadges, TheNewestWhenThereAreTooMany)
{
  ChallengeBadges badges;
  Shown(&badges, {9}, 0, 2);
  EXPECT_EQ(Shown(&badges, {9, 4, 5}, S, 2), (Ids{4, 5}));
}

TEST(ChallengeBadges, AnotherGameStartsOver)
{
  ChallengeBadges badges;
  Shown(&badges, {1}, 0);
  EXPECT_TRUE(Shown(&badges, {1}, 10 * S).empty());
  badges.Reset();
  EXPECT_EQ(Shown(&badges, {1}, 11 * S), Ids{1});
}
