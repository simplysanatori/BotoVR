// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// SPDX-License-Identifier: GPL-3.0-or-later

// The achievement pop-up's queue rules and its animation curves (achievement_toast.h).

#include <algorithm>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include "VideoCommon/VR/FrameUI/achievement_toast.h"

using namespace FrameXr::Achievements;

namespace
{
constexpr int64_t S = 1'000'000'000;

Notice Unlock(uint32_t key)
{
  Notice n;
  n.kind = Kind::Unlocked;
  n.key = key;
  n.title = "Title " + std::to_string(key);
  return n;
}

Notice Progress(uint32_t key, float fraction)
{
  Notice n;
  n.kind = Kind::Progress;
  n.key = key;
  n.title = "Progress " + std::to_string(key);
  n.fraction = fraction;
  return n;
}

Notice Other(Kind kind, const char* title)
{
  Notice n;
  n.kind = kind;
  n.title = title;
  return n;
}

// Drives the queue forward in steps of `step_ns` until `until_ns`, collecting the unlocks begun.
int Drive(NoticeQueue& q, int64_t& now, int64_t until_ns, int64_t step_ns = 50'000'000)
{
  int unlocks = 0;
  while (now < until_ns)
  {
    now += step_ns;
    unlocks += q.Update(now);
  }
  return unlocks;
}

// Long enough for any single notice to be gone (its hold, its fade out).
constexpr int64_t kWholeNotice = 8 * S;
}  // namespace

TEST(AchievementQueue, UnlocksShowOneAfterAnotherInOrder)
{
  NoticeQueue q;
  int64_t now = 0;
  q.Post(Unlock(1), now);
  q.Post(Unlock(2), now);
  EXPECT_EQ(q.Update(now), 1);
  auto shown = q.Current();
  ASSERT_TRUE(shown.has_value());
  EXPECT_EQ(shown->notice->key, 1u);
  EXPECT_EQ(q.Update(now), 0);  // one sound per unlock: not counted again

  now += kWholeNotice;
  EXPECT_EQ(q.Update(now), 1);
  shown = q.Current();
  ASSERT_TRUE(shown.has_value());
  EXPECT_EQ(shown->notice->key, 2u);
  now += kWholeNotice;
  q.Update(now);
  EXPECT_TRUE(q.Idle());
  EXPECT_FALSE(q.Current().has_value());
}

TEST(AchievementQueue, NoticeStaysThroughItsHoldAndFadeThenGoes)
{
  NoticeQueue q;
  int64_t now = 0;
  q.Post(Unlock(1), now);
  q.Update(now);
  const int64_t hold = HoldNs(Unlock(1));
  now = hold + kExitNs - 1;
  q.Update(now);
  EXPECT_TRUE(q.Current().has_value()) << "still fading out";
  now = hold + kExitNs;
  q.Update(now);
  EXPECT_FALSE(q.Current().has_value());
}

TEST(AchievementQueue, NoUnlockIsEverDropped)
{
  NoticeQueue q;
  int64_t now = 0;
  for (uint32_t i = 0; i < 40; ++i)
  {
    q.Post(Unlock(i), now);
  }
  int total = 0;
  for (int guard = 0; guard < 200 && !q.Idle(); ++guard)
  {
    total += Drive(q, now, now + kWholeNotice);
  }
  EXPECT_EQ(total, 40);
  EXPECT_TRUE(q.Idle());
}

TEST(AchievementQueue, OtherNoticesAreCapped)
{
  NoticeQueue q;
  int64_t now = 0;
  q.Post(Unlock(1), now);  // on screen
  for (int i = 0; i < 20; ++i)
  {
    q.Post(Other(Kind::GameStart, "game"), now);
  }
  int shown = 0;
  for (int guard = 0; guard < 100 && !q.Idle(); ++guard)
  {
    now += kWholeNotice;
    q.Update(now);
    if (q.Current())
      ++shown;
  }
  // The unlock, then the newest NoticeQueue::kMaxOther of the rest.
  EXPECT_EQ(shown, static_cast<int>(NoticeQueue::kMaxOther) + 1);
}

TEST(AchievementQueue, CappedOthersDropOldestAndKeepUnlocks)
{
  NoticeQueue q;
  int64_t now = 0;
  // Nine others: the first is dropped when the eighth-from-the-newest comes, before it shows.
  q.Post(Other(Kind::Message, "first"), now);
  for (std::size_t i = 0; i < NoticeQueue::kMaxOther; ++i)
  {
    q.Post(Other(Kind::Message, "later"), now);
  }
  q.Post(Unlock(9), now);
  std::vector<std::string> titles;
  q.Update(now);
  for (int guard = 0; guard < 30 && !q.Idle(); ++guard)
  {
    if (auto s = q.Current())
      titles.push_back(s->notice->title);
    now += kWholeNotice;
    q.Update(now);
  }
  EXPECT_EQ(std::count(titles.begin(), titles.end(), std::string("first")), 0);
  EXPECT_EQ(std::count(titles.begin(), titles.end(), std::string("later")),
            static_cast<std::ptrdiff_t>(NoticeQueue::kMaxOther));
  EXPECT_EQ(std::count(titles.begin(), titles.end(), std::string("Title 9")), 1)
      << "the unlock is never dropped";
}

TEST(AchievementQueue, ProgressReplacesAnOlderWaitingOneForTheSameKey)
{
  NoticeQueue q;
  int64_t now = 0;
  q.Post(Unlock(1), now);
  q.Update(now);  // an unlock is showing, so the progress waits
  q.Post(Progress(7, 0.2f), now);
  q.Post(Progress(7, 0.5f), now);
  q.Post(Progress(8, 0.1f), now);
  now += kWholeNotice;
  q.Update(now);
  auto s = q.Current();
  ASSERT_TRUE(s.has_value());
  EXPECT_EQ(s->notice->key, 7u);
  EXPECT_FLOAT_EQ(s->notice->fraction, 0.5f) << "the newer value replaced the older";
  now += kWholeNotice;
  q.Update(now);
  s = q.Current();
  ASSERT_TRUE(s.has_value());
  EXPECT_EQ(s->notice->key, 8u) << "a different achievement is not replaced";
}

TEST(AchievementQueue, ProgressShowingMovesOnFromWhereItIsNow)
{
  NoticeQueue q;
  int64_t now = 0;
  q.Post(Progress(3, 0.2f), now);
  q.Update(now);
  now += 2 * S;
  q.Update(now);
  EXPECT_NEAR(NoticeQueue::FillAt(*q.Current(), now), 0.2f, 1e-5f);
  q.Post(Progress(3, 0.6f), now);
  auto s = q.Current();
  ASSERT_TRUE(s.has_value());
  EXPECT_FLOAT_EQ(s->fill_from, 0.2f);
  EXPECT_FLOAT_EQ(s->fill_to, 0.6f);
  EXPECT_FLOAT_EQ(NoticeQueue::FillAt(*s, now), 0.2f) << "the bar starts where it was";
  EXPECT_NEAR(NoticeQueue::FillAt(*s, now + kFillNs), 0.6f, 1e-5f);
}

TEST(AchievementQueue, ProgressNeverHoldsBackAnUnlock)
{
  NoticeQueue q;
  int64_t now = 0;
  q.Post(Progress(5, 0.3f), now);
  q.Update(now);
  now += 100'000'000;
  q.Update(now);  // the progress has its bar and is in its hold
  q.Post(Unlock(42), now);
  // The progress ends (its fade out, the only wait), and the unlock begins right after it.
  EXPECT_EQ(q.Update(now), 0);
  auto s = q.Current();
  ASSERT_TRUE(s.has_value());
  EXPECT_EQ(s->notice->kind, Kind::Progress) << "still fading out";
  now += kExitNs;
  EXPECT_EQ(q.Update(now), 1);
  s = q.Current();
  ASSERT_TRUE(s.has_value());
  EXPECT_EQ(s->notice->kind, Kind::Unlocked);
}

TEST(AchievementQueue, InterruptedProgressShowsAgainLater)
{
  NoticeQueue q;
  int64_t now = 0;
  q.Post(Progress(5, 0.3f), now);
  q.Update(now);
  now += 100'000'000;
  q.Update(now);
  q.Post(Unlock(42), now);
  now += kWholeNotice;
  q.Update(now);  // the unlock is past
  now += kWholeNotice;
  q.Update(now);  // so the progress comes back, with its value
  auto s = q.Current();
  ASSERT_TRUE(s.has_value());
  EXPECT_EQ(s->notice->kind, Kind::Progress);
  EXPECT_FLOAT_EQ(s->notice->fraction, 0.3f);
}

TEST(AchievementQueue, ProgressKeysAreCapped)
{
  NoticeQueue q;
  int64_t now = 0;
  q.Post(Unlock(1), now);
  q.Update(now);
  for (uint32_t k = 10; k < 10 + 6; ++k)
  {
    q.Post(Progress(k, 0.5f), now);
  }
  std::vector<uint32_t> keys;
  for (int guard = 0; guard < 30 && !q.Idle(); ++guard)
  {
    now += kWholeNotice;
    q.Update(now);
    if (auto s = q.Current())
      keys.push_back(s->notice->key);
  }
  EXPECT_EQ(keys.size(), NoticeQueue::kMaxProgress);
  EXPECT_EQ(keys.front(), 12u) << "the two oldest were dropped";
}

TEST(AchievementQueue, PostingFromManyThreadsLosesNoUnlock)
{
  NoticeQueue q;
  constexpr int kThreads = 4;
  constexpr int kEach = 500;
  std::vector<std::thread> threads;
  for (int t = 0; t < kThreads; ++t)
  {
    threads.emplace_back([&q, t] {
      for (int i = 0; i < kEach; ++i)
      {
        q.Post(Unlock(static_cast<uint32_t>(t * kEach + i)), 0);
      }
    });
  }
  for (auto& th : threads)
    th.join();
  int64_t now = 0;
  int total = 0;
  for (int guard = 0; guard < 100000 && !q.Idle(); ++guard)
  {
    now += kWholeNotice;
    total += q.Update(now);
  }
  EXPECT_EQ(total, kThreads * kEach);
}

TEST(AchievementAnimation, SlidesAndFadesInAndOut)
{
  const int64_t hold = 5 * S;
  EXPECT_FLOAT_EQ(LookAt(0, hold).alpha, 0.0f);
  EXPECT_FLOAT_EQ(LookAt(0, hold).slide, 1.0f);
  EXPECT_FLOAT_EQ(LookAt(kEnterNs, hold).alpha, 1.0f);
  EXPECT_FLOAT_EQ(LookAt(kEnterNs, hold).slide, 0.0f);
  // Rising monotonically through the fade in.
  float last = -1.0f;
  for (int64_t t = 0; t <= kEnterNs; t += kEnterNs / 20)
  {
    const float a = LookAt(t, hold).alpha;
    EXPECT_GE(a, last);
    last = a;
  }
  EXPECT_FLOAT_EQ(LookAt(hold - 1, hold).alpha, 1.0f);
  EXPECT_FLOAT_EQ(LookAt(hold, hold).alpha, 1.0f);
  EXPECT_NEAR(LookAt(hold + kExitNs / 2, hold).alpha, 0.75f, 1e-5f);
  EXPECT_FLOAT_EQ(LookAt(hold + kExitNs, hold).alpha, 0.0f);
  EXPECT_FLOAT_EQ(LookAt(hold + kExitNs, hold).slide, 1.0f);
}

TEST(AchievementAnimation, IsAPureFunctionOfTime)
{
  for (int64_t t = 0; t < 6 * S; t += S / 7)
  {
    const Look a = LookAt(t, 5 * S);
    const Look b = LookAt(t, 5 * S);
    EXPECT_FLOAT_EQ(a.alpha, b.alpha);
    EXPECT_FLOAT_EQ(a.slide, b.slide);
    EXPECT_GE(a.alpha, 0.0f);
    EXPECT_LE(a.alpha, 1.0f);
  }
}

TEST(AchievementAnimation, ProgressFillEasesFromOldToNew)
{
  EXPECT_FLOAT_EQ(ProgressFill(0.2f, 0.6f, 0), 0.2f);
  EXPECT_FLOAT_EQ(ProgressFill(0.2f, 0.6f, -5), 0.2f);
  EXPECT_FLOAT_EQ(ProgressFill(0.2f, 0.6f, kFillNs), 0.6f);
  EXPECT_FLOAT_EQ(ProgressFill(0.2f, 0.6f, 2 * kFillNs), 0.6f);
  EXPECT_NEAR(ProgressFill(0.2f, 0.6f, kFillNs / 2), 0.4f, 1e-5f);
  float last = 0.2f;
  for (int64_t t = 0; t <= kFillNs; t += kFillNs / 30)
  {
    const float v = ProgressFill(0.2f, 0.6f, t);
    EXPECT_GE(v, last);
    last = v;
  }
  // Downwards too (a value that went back).
  EXPECT_NEAR(ProgressFill(0.6f, 0.2f, kFillNs), 0.2f, 1e-5f);
}

TEST(AchievementAnimation, TimeLeftRunsDownTheHold)
{
  const int64_t hold = 5 * S;
  EXPECT_FLOAT_EQ(TimeLeft(0, hold), 1.0f);
  EXPECT_FLOAT_EQ(TimeLeft(kEnterNs, hold), 1.0f);
  EXPECT_NEAR(TimeLeft((kEnterNs + hold) / 2, hold), 0.5f, 1e-5f);
  EXPECT_FLOAT_EQ(TimeLeft(hold, hold), 0.0f);
  EXPECT_FLOAT_EQ(TimeLeft(hold + S, hold), 0.0f);
  EXPECT_FLOAT_EQ(TimeLeft(S, 0), 0.0f) << "no hold, no bar";
}

TEST(AchievementAnimation, HoldsDependOnTheKind)
{
  EXPECT_GT(HoldNs(Unlock(1)), HoldNs(Progress(1, 0.5f)));
  Notice error = Other(Kind::Message, "lost");
  error.tone = Tone::Error;
  Notice info = Other(Kind::Message, "signed in");
  EXPECT_GT(HoldNs(error), HoldNs(info));
}
