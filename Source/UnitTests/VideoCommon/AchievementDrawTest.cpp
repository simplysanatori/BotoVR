// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// SPDX-License-Identifier: GPL-3.0-or-later

// The achievement pop-up's card: its size, the text it shows (folded to what the font draws,
// cut with "..." to fit), and a test-only render of every kind to PNG files.
//
// The pictures are written only when AF_ACHIEVEMENT_PICTURES names a folder:
//   AF_ACHIEVEMENT_PICTURES=/some/folder ./Binaries/Tests/tests --gtest_filter='AchievementDraw*'

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "Common/Image.h"
#include "VideoCommon/VR/FrameUI/achievement_draw.h"
#include "VideoCommon/VR/FrameUI/md3_fonts.h"
#include "VideoCommon/VR/FrameUI/ui_canvas.h"
#include "VideoCommon/VR/FrameUI/ui_ttf.h"

using namespace FrameXr::Achievements;
namespace ui = frame_xr::ui;

namespace
{
constexpr float PX_PER_DP = 2.0f;

ui::TtfFont& Font()
{
  static ui::TtfFont* font = [] {
    auto* f = new ui::TtfFont; // never destroyed, as the drawing's own font
    f->LoadBase64(FrameXr::Menu::Fonts::kSans400);
    return f;
  }();
  return *font;
}

// A round badge with a ring: opaque, and with clear corners (a badge may be either).
Badge SampleBadge(bool clear_corners)
{
  Badge b;
  b.w = 64;
  b.h = 64;
  b.rgba.assign(64 * 64 * 4, 0);
  for (int y = 0; y < 64; ++y)
  {
    for (int x = 0; x < 64; ++x)
    {
      const float dx = x - 31.5f, dy = y - 31.5f;
      const float r = std::sqrt(dx * dx + dy * dy);
      uint8_t* p = &b.rgba[(static_cast<std::size_t>(y) * 64 + x) * 4];
      if (r > 31.0f && clear_corners)
        continue;
      const bool ring = r > 20.0f && r < 26.0f;
      p[0] = ring ? 250 : static_cast<uint8_t>(60 + x * 2);
      p[1] = ring ? 210 : static_cast<uint8_t>(120 + y);
      p[2] = ring ? 60 : 200;
      p[3] = 255;
    }
  }
  return b;
}

Notice Unlock(std::string title, std::string desc, uint32_t points, bool hard, Badge badge)
{
  Notice n;
  n.kind = Kind::Unlocked;
  n.title = std::move(title);
  n.description = std::move(desc);
  n.points = points;
  n.hardcore = hard;
  n.badge = std::move(badge);
  return n;
}

// Every kind, with the cases that matter: long text, accents, Japanese, no badge, both accents.
std::vector<std::pair<std::string, Notice>> Samples()
{
  std::vector<std::pair<std::string, Notice>> out;
  out.emplace_back("unlock-long", Unlock("Collect the Mushroom from the Castle Ruins at Night",
                                         "Reach the end of the level without taking any damage from the "
                                         "enemies on the way, which is much harder than it sounds.",
                                         10, false, SampleBadge(false)));
  out.emplace_back("unlock-hardcore", Unlock("First Blood", "Defeat your first enemy.", 25, true,
                                             Badge{}));
  out.emplace_back("unlock-accents", Unlock("Caf\xC3\xA9 Cr\xC3\xA8me D\xC3\xA9j\xC3\xA0 Vu",
                                            "\xC3\x87" "a marche tr\xC3\xA8s bien.", 5, false,
                                            SampleBadge(true)));
  out.emplace_back("unlock-japanese", Unlock("\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E\xE3\x81\xAE\xE3\x82\xBF\xE3\x82\xA4\xE3\x83\x88\xE3\x83\xAB",
                                             "\xE8\xAA\xAC\xE6\x98\x8E\xE6\x96\x87\xE3\x81\xA7\xE3\x81\x99\xE3\x80\x82",
                                             5, false, SampleBadge(false)));
  Notice progress;
  progress.kind = Kind::Progress;
  progress.title = "Collect 50 Coins";
  progress.value = "12/50";
  progress.fraction = 0.24f;
  progress.description = "Gather coins across all worlds.";
  out.emplace_back("progress-mid", progress);
  progress.hardcore = true;
  progress.value = "50/50";
  progress.fraction = 1.0f;
  progress.title = "Hardcore Collector";
  progress.description.clear();
  out.emplace_back("progress-full-hardcore", progress);
  Notice start;
  start.kind = Kind::GameStart;
  start.title = "Super Adventure Bros";
  start.unlocked = 7;
  start.total = 50;
  start.points = 340;
  start.badge = SampleBadge(false);
  out.emplace_back("game-start", start);
  Notice mastered = start;
  mastered.kind = Kind::Mastered;
  mastered.unlocked = 50;
  mastered.points = 1000;
  mastered.hardcore = true;
  out.emplace_back("mastered-hardcore", mastered);
  mastered.hardcore = false;
  out.emplace_back("completed", mastered);
  Notice lb;
  lb.kind = Kind::LeaderboardStarted;
  lb.title = "Fastest Lap - Ribbon Hills";
  out.emplace_back("leaderboard-started", lb);
  lb.kind = Kind::LeaderboardFailed;
  out.emplace_back("leaderboard-failed", lb);
  lb.kind = Kind::LeaderboardSubmitted;
  lb.value = "1:23.45";
  out.emplace_back("leaderboard-submitted", lb);
  Notice msg;
  msg.kind = Kind::Message;
  msg.title = "Signed in";
  out.emplace_back("message-info", msg);
  msg.title = "Connection lost. Unlocks will be sent when it returns.";
  msg.tone = Tone::Error;
  out.emplace_back("message-error", msg);
  msg.title = "Hardcore is off for this session.";
  msg.tone = Tone::Warning;
  out.emplace_back("message-warning", msg);
  return out;
}

// The card over a background of `bg` (0xRRGGBB), straight RGBA for the PNG.
std::vector<uint8_t> OverBackground(const ui::Canvas& cv, uint32_t bg)
{
  std::vector<uint8_t> out(cv.px.size() * 4);
  const int br = static_cast<int>((bg >> 16) & 255), bgc = static_cast<int>((bg >> 8) & 255),
            bb = static_cast<int>(bg & 255);
  for (std::size_t i = 0; i < cv.px.size(); ++i)
  {
    const uint32_t p = cv.px[i];
    const int r = p & 255, g = (p >> 8) & 255, b = (p >> 16) & 255, a = (p >> 24) & 255;
    out[i * 4 + 0] = static_cast<uint8_t>(std::min(255, r + br * (255 - a) / 255));
    out[i * 4 + 1] = static_cast<uint8_t>(std::min(255, g + bgc * (255 - a) / 255));
    out[i * 4 + 2] = static_cast<uint8_t>(std::min(255, b + bb * (255 - a) / 255));
    out[i * 4 + 3] = 255;
  }
  return out;
}
}  // namespace

TEST(AchievementDraw, CardIsTheSizeItIsDrawnAt)
{
  EXPECT_EQ(CardPixelsW(2.0f), 720);
  EXPECT_EQ(CardPixelsH(2.0f), 224);
  EXPECT_NEAR(kCardAspect, 360.0f / 112.0f, 1e-5f);
}

TEST(AchievementDraw, NothingIsDrawnWhenFullyFaded)
{
  ui::Canvas cv;
  DrawNotice(cv, PX_PER_DP, Unlock("Title", "Description", 5, false, Badge{}), Frame{0.0f});
  for (const uint32_t p : cv.px)
  {
    EXPECT_EQ(p, 0u);
  }
}

TEST(AchievementDraw, CardHasRoundCornersAndIsOpaqueInside)
{
  ui::Canvas cv;
  DrawNotice(cv, PX_PER_DP, Unlock("Title", "Description", 5, false, SampleBadge(false)), Frame{1.0f, 0.0f, 0.5f});
  const auto alpha_at = [&](int x, int y) {
    return static_cast<int>((cv.px[static_cast<std::size_t>(y) * cv.w + x] >> 24) & 255);
  };
  EXPECT_EQ(alpha_at(0, 0), 0) << "outside the rounded corner";
  EXPECT_EQ(alpha_at(cv.w / 2, cv.h / 2), 255);
  EXPECT_EQ(alpha_at(cv.w - 1, cv.h - 1), 0);
}

TEST(AchievementDraw, FoldsWhatTheFontCannotDraw)
{
  EXPECT_EQ(Printable("plain ASCII"), "plain ASCII");
  const std::string cafe = Printable("Caf\xC3\xA9");
  EXPECT_TRUE(cafe == "Caf\xC3\xA9" || cafe == "Cafe") << "an accent kept, or folded to its letter";
  if (!Font().HasGlyph(0x65E5))
  {
    EXPECT_EQ(Printable("\xE6\x97\xA5\xE6\x9C\xAC"), "??") << "no CJK face: a plain mark each";
  }
}

TEST(AchievementDraw, LongTitlesEndInAnEllipsisAndFit)
{
  const std::string title = "Collect the Mushroom from the Castle Ruins at Night and Survive";
  const auto lines = ui::WrapText([](const std::string& s) { return Font().Width(18.0f, s); },
                                  title, 240.0f, 1);
  ASSERT_EQ(lines.size(), 1u);
  EXPECT_LE(Font().Width(18.0f, lines[0]), 240.0f + 0.01f);
  EXPECT_EQ(lines[0].substr(lines[0].size() - 3), "...");
  const auto fits = ui::WrapText([](const std::string& s) { return Font().Width(18.0f, s); },
                                 "Short", 240.0f, 1);
  EXPECT_EQ(fits, std::vector<std::string>{"Short"});
}

TEST(AchievementDraw, DescriptionsTakeAtMostTwoLines)
{
  const std::string desc = "Reach the end of the level without taking any damage from the enemies on the way, "
                           "which is much harder than it sounds and needs practice.";
  const auto lines = ui::WrapText([](const std::string& s) { return Font().Width(14.0f, s); },
                                  desc, 240.0f, 2);
  EXPECT_EQ(lines.size(), 2u);
  EXPECT_EQ(lines.back().substr(lines.back().size() - 3), "...");
}

// Test only: every kind, on a dark and on a bright background, as PNG files in the folder named by
// AF_ACHIEVEMENT_PICTURES. Look at them; they are the check on alignment, clipping and contrast.
TEST(AchievementDraw, RendersEveryKindToPictures)
{
  const char* folder = std::getenv("AF_ACHIEVEMENT_PICTURES");
  if (folder == nullptr || *folder == '\0')
  {
    GTEST_SKIP() << "set AF_ACHIEVEMENT_PICTURES to a folder to write the pictures";
  }
  std::filesystem::create_directories(folder);
  constexpr uint32_t DARK = 0x14161C;
  constexpr uint32_t BRIGHT = 0xF2F0E6;
  for (const auto& [name, notice] : Samples())
  {
    for (const bool dark : {true, false})
    {
      ui::Canvas cv;
      DrawNotice(cv, PX_PER_DP, notice, Frame{1.0f, notice.fraction, 0.6f});
      const std::vector<uint8_t> rgba = OverBackground(cv, dark ? DARK : BRIGHT);
      const std::string path = std::string(folder) + "/" + name + (dark ? "-dark" : "-bright") + ".png";
      ASSERT_TRUE(Common::SavePNG(path, rgba.data(), Common::ImageByteFormat::RGBA,
                                  static_cast<u32>(cv.w), static_cast<u32>(cv.h),
                                  static_cast<u32>(cv.w * 4)))
          << path;
    }
  }
}
