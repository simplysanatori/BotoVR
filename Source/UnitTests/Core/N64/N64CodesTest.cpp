// Copyright 2026 Boto VR contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <fmt/format.h>
#include <gtest/gtest.h>

#include "Common/Config/Config.h"
#include "Common/FileUtil.h"
#include "Common/StringUtil.h"
#include "Core/GameMods/GameMods.h"
#include "Core/GameMods/GameModsInternal.h"
#include "Core/GameMods/N64Codes.h"
#include "Core/N64/GameShark.h"
#include "UICommon/UICommon.h"

using namespace GameMods;
using ActionReplay::AREntry;

constexpr const char* MARIO = "NSME-635A2BFF8B022326";

TEST(N64Codes, ModsID)
{
  EXPECT_EQ(GetN64ModsID("NSME", 0x635A2BFF, 0x8B022326), MARIO);
  EXPECT_EQ(ParseN64ModsID(MARIO), "NSME");
  EXPECT_EQ(ParseN64ModsID(GetN64ModsID("my-homebrew", 0, 1)), "my-homebrew");
  // A disc's, a Wii U game's and a cartridge without its checksums.
  for (const char* const id : {"", "GALE01", "0005000010145c00", "NSME", "-635A2BFF8B022326"})
    EXPECT_FALSE(ParseN64ModsID(id)) << id;
}

TEST(N64Codes, Aspect)
{
  EXPECT_FLOAT_EQ(GetN64CodeAspect("Anamorphic Widescreen (2)"), 16.0f / 9.0f);
  EXPECT_FLOAT_EQ(GetN64CodeAspect("Ultra Widescreen (21:9)"), 21.0f / 9.0f);
  EXPECT_EQ(GetN64CodeAspect("Wide Screen Always Off"), 0.0f);
}

TEST(N64Codes, Mupen64Plus)
{
  constexpr std::string_view TEXT = "// A comment\n"
                                    "\ncrc 635A2BFF-8B022326-C:4A\ngn OTHER\n cn Not This\n"
                                    "  80000000 0001\n"
                                    "\r\ncrc 635A2BFF-8B022326-C:45\r\ngn SUPER MARIO 64\r\n"
                                    " cn [Player 1]\\Infinite\\Lives\r\n"
                                    "  cd Lots of them \r\n"
                                    "  8033B21D 0064\r\n"
                                    " cn Needs the Button\r\n"
                                    "  8933B218 00FF\r\n"
                                    " cn Does Nothing\r\n"
                                    "  D033AFA1 0020\r\n"
                                    " cn Cap\r\n"
                                    "  8033B177 ???? 0012:\"Invisible\",0015:\"Metal\"\r\n"
                                    "\ncrc 00000000-00000000-C:45\n cn Not This Either\n"
                                    "  80000000 0001\n";
  const std::vector<N64Code> codes = Internal::ParseMupen64PlusCheats(TEXT, MARIO);
  ASSERT_EQ(codes.size(), 2u);
  EXPECT_EQ(codes[0].code.name, "Player 1: Infinite: Lives");
  EXPECT_EQ(codes[0].group, "Player 1");
  EXPECT_EQ(codes[0].notes, "Lots of them");
  EXPECT_EQ(codes[0].code.ops, (std::vector<AREntry>{{0x8033B21D, 0x64}}));
  EXPECT_FALSE(codes[0].code.enabled);
  EXPECT_EQ(codes[1].code.name, "Cap");
  EXPECT_EQ(codes[1].group, "");
  ASSERT_EQ(codes[1].code.choices.size(), 2u);
  EXPECT_EQ(codes[1].code.choices[1].name, "Metal");
  EXPECT_TRUE(Internal::ParseMupen64PlusCheats(TEXT, "NSMP-635A2BFF8B022326").empty());
}

TEST(N64Codes, Project64)
{
  const std::vector<N64Code> codes =
      Internal::ParseProject64Codes("[1FBAF161-2C1C54F1-C:41]\nName=1080 Snowboarding (JU)\n\n"
                                    "$Widescreen\nOnByDefault=1\n810F8FE8 240E\n810F8FEA 01AB\n\n"
                                    "$For Another Renderer\nPluginList=Glide64 For PJ64\n"
                                    "80263B41 00FF\n\n"
                                    "$Play As\nNote=In a match\n8001A0E7 00??\n8001A0E8 00??\n"
                                    "00 \"Dion\" Blaster\n01 Kensuke Kimachi\n\n"
                                    "$Whole Value\n8101A0E6 ????\n0102 One\n\n"
                                    "$Two Kinds\n8001A0E7 00??\n8101A0E6 ??00\n00 One\n\n"
                                    "$Nothing\n\n");
  ASSERT_EQ(codes.size(), 3u);
  EXPECT_EQ(codes[0].code.name, "Widescreen");
  EXPECT_EQ(codes[0].code.ops, (std::vector<AREntry>{{0x810F8FE8, 0x240E}, {0x810F8FEA, 0x01AB}}));
  EXPECT_EQ(codes[1].code.name, "Play As");
  EXPECT_EQ(codes[1].notes, "In a match");
  ASSERT_EQ(codes[1].code.choices.size(), 2u);
  EXPECT_EQ(codes[1].code.choices[0].name, "'Dion' Blaster");
  EXPECT_EQ(codes[1].code.choices[1].value, 1u);
  EXPECT_EQ(codes[1].code.choice_lines.size(), 2u);
  EXPECT_EQ(codes[2].code.choices[0].value, 0x102u);
}

TEST(N64Codes, Libretro)
{
  const std::vector<N64Code> codes = Internal::ParseLibretroCheats(
      "cheats = 4\n\ncheat0_desc = \"Activator 1\"\ncheat0_code = \"D0121758 0000\"\n"
      "cheat0_enable = false\n\ncheat1_desc = \"Code (<u>Must</u> Be On)\"\n"
      "cheat1_code = \"D0121758 0020+8012171D 00FF\"\n\ncheat2_desc = \"\"\ncheat2_code = \"\"\n"
      "cheat3_desc = \"Lives\"\ncheat3_code = \"8012171E+0001+8012171F+0002\"\n");
  ASSERT_EQ(codes.size(), 2u);
  EXPECT_EQ(codes[0].code.name, "Code (Must Be On)");
  EXPECT_EQ(codes[0].code.ops.size(), 2u);
  EXPECT_EQ(codes[1].code.ops, (std::vector<AREntry>{{0x8012171E, 1}, {0x8012171F, 2}}));
}

class N64CodesFiles : public testing::Test
{
protected:
  void SetUp() override
  {
    if (!File::Exists(File::GetSysDirectory() + "GameMods/n64-cheats.txt"))
      GTEST_SKIP() << "the Sys folder is not where this binary looks";
    m_dir = File::CreateTempDir();
    UICommon::SetUserDirectory(m_dir);
    Config::Init();
    File::CreateFullPath(File::GetUserPath(D_GAMESETTINGS_IDX));
    ResetCatalog();
  }
  void TearDown() override
  {
    if (m_dir.empty())
      return;
    Config::Shutdown();
    File::DeleteDirRecursively(m_dir);
    ResetCatalog();
  }
  static void ResetCatalog() { Internal::ResetCatalogCache(); }
  static std::vector<Item> Get(const char* id) { return GetItems(List::Mods, id, 0); }

  std::string m_dir;
};

// What ships can be used: every name once, every code one that Boto applies.
TEST_F(N64CodesFiles, Shipped)
{
  std::string cheats, index;
  ASSERT_TRUE(File::ReadFileToString(File::GetSysDirectory() + "GameMods/n64-cheats.txt", cheats));
  ASSERT_TRUE(
      File::ReadFileToString(File::GetSysDirectory() + "GameMods/n64-code-files.tsv", index));
  std::set<std::string> games;
  for (const std::string& line : SplitString(index, '\n'))
  {
    if (line.size() < 22 || line[4] != '-')
      continue;
    const std::string id = line.substr(0, 21);
    const std::vector<Internal::N64CodeFile> files = Internal::ParseN64CodeFiles(index, id);
    ASSERT_FALSE(files.empty()) << id;
    for (const Internal::N64CodeFile& file : files)
    {
      EXPECT_TRUE(file.url.starts_with("https://raw.githubusercontent.com/")) << file.url;
      EXPECT_EQ(file.url.find(' '), std::string::npos) << file.url;
      EXPECT_FALSE(file.about.empty());
    }
    games.insert(id);
  }
  EXPECT_GT(games.size(), 300u);

  size_t with_cheats = 0, codes = 0;
  size_t at = 0;
  while ((at = cheats.find("\ncrc ", at)) != std::string::npos)
  {
    at += 5;
    const std::string id = fmt::format(
        "NXX{}-{}{}", static_cast<char>(std::stoi(cheats.substr(at + 20, 2), nullptr, 16)),
        cheats.substr(at, 8), cheats.substr(at + 9, 8));
    const std::vector<N64Code> known = GetN64Codes(id);
    std::set<std::string> names;
    for (const N64Code& code : known)
    {
      EXPECT_TRUE(names.insert(code.code.name).second) << id << ' ' << code.code.name;
      EXPECT_FALSE(code.code.ops.empty());
    }
    with_cheats += !known.empty();
    codes += known.size();
  }
  EXPECT_GT(with_cheats, 540u);
  EXPECT_GT(codes, 9000u);
}

TEST_F(N64CodesFiles, OnAndOff)
{
  // The mod, the download, the codes of the list of mods, then the cheats with the groups together.
  std::vector<Item> items = Get(MARIO);
  ASSERT_GT(items.size(), 20u);
  EXPECT_TRUE(items[0].downloads);
  EXPECT_EQ(items[1].id, "n64-codes");
  EXPECT_EQ(items[1].name, "Project64 Codes");
  EXPECT_EQ(items[1].notes, "16:9 Widescreen, 21:9 Widescreen");
  EXPECT_EQ(items[2].name, "Able To Turn Camera In More Places");
  EXPECT_EQ(items[2].author, "libretro-database");
  std::set<std::string> done;
  for (size_t i = 1; i < items.size(); ++i)
  {
    if (items[i].group != items[i - 1].group && !items[i].group.empty())
    {
      EXPECT_TRUE(done.insert(items[i].group).second) << items[i].group;
    }
  }
  // Another version of the game has other addresses, and just the ID none.
  EXPECT_FALSE(std::ranges::contains(Get("NSMJ-4EAA3D0E74757C24"), items[2].id, &Item::id));
  EXPECT_EQ(Get("NSME").size(), 1u);

  const std::string lives = "Infinite: Lives";
  const std::string cap = "Mario's Cap: On Options";
  const auto find = [&](const std::string& id) {
    items = Get(MARIO);
    return *std::ranges::find(items, id, &Item::id);
  };
  EXPECT_EQ(find(lives).state, State::Off);
  ASSERT_TRUE(SetEnabled(List::Mods, MARIO, lives, true).ok);
  ASSERT_TRUE(SetEnabled(List::Mods, MARIO, cap, true).ok);
  ASSERT_TRUE(SetChoice(MARIO, cap, "", "Metal Mario").ok);
  EXPECT_FALSE(SetChoice(MARIO, cap, "", "Another").ok);
  EXPECT_FALSE(SetEnabled(List::Mods, MARIO, "Not a Code", true).ok);
  EXPECT_EQ(find(lives).state, State::On);
  EXPECT_EQ(find(cap).choices[0].options[static_cast<size_t>(find(cap).choices[0].chosen)],
            "Metal Mario");

  // Only what is on is in the player's file, and the game runs with it.
  std::string ini;
  const std::string path = File::GetUserPath(D_GAMESETTINGS_IDX) + "NSME.ini";
  ASSERT_TRUE(File::ReadFileToString(path, ini));
  EXPECT_EQ(ini.find("8033B21D"), std::string::npos);
  EXPECT_NE(ini.find("$Infinite: Lives"), std::string::npos);
  EXPECT_NE(ini.find("EnableCheats"), std::string::npos);
  EXPECT_NE(ini.find("0015 $Mario's Cap: On Options"), std::string::npos);
  EXPECT_EQ(ini.find("Debug Mode"), std::string::npos);
  const auto codes = GameShark::LoadGameCodes(MARIO, 0);
  const auto on = std::ranges::find(codes, lives, &ActionReplay::ARCode::name);
  ASSERT_NE(on, codes.end());
  EXPECT_TRUE(on->enabled);
  EXPECT_FALSE(on->user_defined);
  EXPECT_EQ(on->ops, (std::vector<AREntry>{{0x8033B21D, 0x64}}));

  // One of the player's own of the same name is used instead, and is before the others.
  std::vector<ActionReplay::ARCode> own{*on};
  own[0].user_defined = true;
  own[0].ops[0].value = 5;
  ASSERT_TRUE(GameShark::SaveGameCodes(MARIO, own));
  const auto with_own = GameShark::LoadGameCodes(MARIO, 0);
  EXPECT_EQ(with_own.size(), codes.size());
  EXPECT_EQ(with_own[0].name, lives);
  EXPECT_EQ(with_own[0].ops[0].value, 5u);
  EXPECT_EQ(std::ranges::count(with_own, lives, &ActionReplay::ARCode::name), 1);
}

// The real download. BOTOVR_N64_CODES_TEST=1.
TEST_F(N64CodesFiles, DownloadForReal)
{
  if (!std::getenv("BOTOVR_N64_CODES_TEST"))
    GTEST_SKIP() << "BOTOVR_N64_CODES_TEST is not set";
  const size_t before = Get(MARIO).size();
  // The enhancements beside mupen64plus' cheats, a game that only Project64 has, and one of
  // libretro's.
  for (const char* const id : {MARIO, "NOBE-0ADAECA7B17F9795", "NRSE-C7F30CFAECB0FA36"})
  {
    const std::vector<Item> items = Get(id);
    const auto download = std::ranges::find(items, "n64-codes", &Item::id);
    if (download == items.end())
    {
      ADD_FAILURE() << id;
      continue;
    }
    ASSERT_TRUE(StartInstall(List::Mods, id, download->id));
    Progress progress;
    do
    {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
      progress = GetProgress();
    } while (progress.phase == Progress::Phase::Downloading ||
             progress.phase == Progress::Phase::Unpacking);
    EXPECT_EQ(progress.phase, Progress::Phase::Done) << progress.error;
    const std::vector<Item> after = Get(id);
    EXPECT_FALSE(std::ranges::contains(after, "n64-codes", &Item::id));
    EXPECT_GE(after.size(), items.size()) << id;
    std::cout << id << ": " << items.size() << " -> " << after.size() << '\n';
  }
  // The download is gone, and its two codes are there.
  EXPECT_EQ(Get(MARIO).size(), before + 1);
  EXPECT_TRUE(std::ranges::contains(Get(MARIO), "16:9 Widescreen", &Item::id));
  Internal::StopWorkers();
}
