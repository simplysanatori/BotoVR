// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <gtest/gtest.h>
#include <picojson.h>

#include "Common/CommonPaths.h"
#include "Common/FileUtil.h"
#include "Common/IOFile.h"
#include "Common/IniFile.h"
#include "Common/StringUtil.h"
#include "Core/ActionReplay.h"
#include "Core/ConfigManager.h"
#include "Core/GameMods/GameMods.h"
#include "Core/GameMods/GameModsInternal.h"
#include "Core/GameMods/RomPatch.h"
#include "Core/GeckoCodeConfig.h"
#include "Core/PatchEngine.h"
#include "Core/WiiU/WiiUGameInfo.h"
#include "Core/WiiU/WiiUPacks.h"
#include "DiscIO/GameModDescriptor.h"
#include "DiscIO/RiivolutionParser.h"

namespace fs = std::filesystem;
namespace Internal = GameMods::Internal;

namespace
{
constexpr const char* GAME = "GFEE01";

std::string Entry(const std::string& id, const std::string& extra, const std::string& game = GAME)
{
  return R"({"id":")" + id + R"(","name":"Name )" + id + R"(","title":"Game","game_ids":[")" + game +
         R"("],"author":"Someone","licence":"Not stated","homepage":"https://example.com/x",)"
         R"("notes":"A note.",)" +
         extra + "}";
}

std::string Catalog(const std::vector<std::string>& mods, const char* key = "mods")
{
  std::string list;
  for (const auto& m : mods)
    list += (list.empty() ? "" : ",") + m;
  return std::string(R"({"schema":1,")") + key + R"(":[)" + list + "]}";
}

// A zip with stored (uncompressed) files, written by hand so that any name can be put in it.
std::string MakeZip(const std::vector<std::pair<std::string, std::string>>& files)
{
  const auto crc = [](const std::string& s) {
    u32 c = 0xFFFFFFFF;
    for (const unsigned char b : s)
    {
      c ^= b;
      for (int i = 0; i < 8; ++i)
        c = (c >> 1) ^ (0xEDB88320 & (0 - (c & 1)));
    }
    return ~c;
  };
  const auto le = [](std::string& out, u32 v, int bytes) {
    for (int i = 0; i < bytes; ++i)
      out.push_back(static_cast<char>((v >> (8 * i)) & 0xFF));
  };
  std::string data, central;
  for (const auto& [name, content] : files)
  {
    const u32 offset = static_cast<u32>(data.size());
    le(data, 0x04034b50, 4);
    le(data, 10, 2);
    le(data, 0, 2);
    le(data, 0, 2);
    le(data, 0, 4);
    le(data, crc(content), 4);
    le(data, static_cast<u32>(content.size()), 4);
    le(data, static_cast<u32>(content.size()), 4);
    le(data, static_cast<u32>(name.size()), 2);
    le(data, 0, 2);
    data += name + content;
    le(central, 0x02014b50, 4);
    le(central, 20, 2);
    le(central, 10, 2);
    le(central, 0, 2);
    le(central, 0, 2);
    le(central, 0, 4);
    le(central, crc(content), 4);
    le(central, static_cast<u32>(content.size()), 4);
    le(central, static_cast<u32>(content.size()), 4);
    le(central, static_cast<u32>(name.size()), 2);
    le(central, 0, 2);
    le(central, 0, 2);
    le(central, 0, 2);
    le(central, 0, 2);
    le(central, name.back() == '/' ? 0x10 : 0, 4);
    le(central, offset, 4);
    central += name;
  }
  std::string zip = data + central;
  le(zip, 0x06054b50, 4);
  le(zip, 0, 2);
  le(zip, 0, 2);
  le(zip, static_cast<u32>(files.size()), 2);
  le(zip, static_cast<u32>(files.size()), 2);
  le(zip, static_cast<u32>(central.size()), 4);
  le(zip, static_cast<u32>(data.size()), 4);
  le(zip, 0, 2);
  return zip;
}

class GameModsTest : public ::testing::Test
{
protected:
  void SetUp() override
  {
    m_old_user = File::GetUserPath(D_USER_IDX);
    m_dir = File::CreateTempDir();
    ASSERT_FALSE(m_dir.empty());
    File::SetUserPath(D_USER_IDX, m_dir + DIR_SEP);
    Internal::ResetCatalogCache();
  }

  void TearDown() override
  {
    Internal::ResetCatalogCache();
    File::SetUserPath(D_USER_IDX, m_old_user);
    File::DeleteDirRecursively(m_dir);
  }

  void SetCatalog(GameMods::List list, const std::string& json)
  {
    const std::string path = Internal::CatalogCachePath(list);
    File::CreateFullPath(path);
    ASSERT_TRUE(File::WriteStringToFile(path, json));
    Internal::ResetCatalogCache();
  }

  static Common::IniFile Ini()
  {
    Common::IniFile ini;
    ini.Load(File::GetUserPath(D_GAMESETTINGS_IDX) + GAME + ".ini");
    return ini;
  }

  static void WriteIni(const std::string& text)
  {
    File::CreateFullPath(File::GetUserPath(D_GAMESETTINGS_IDX));
    ASSERT_TRUE(File::WriteStringToFile(File::GetUserPath(D_GAMESETTINGS_IDX) + GAME + ".ini", text));
  }

  static std::string Value(const char* section, const char* key)
  {
    std::string value = "<none>";
    Ini().GetIfExists(section, key, &value);
    return value;
  }

  static GameMods::State StateOf(GameMods::List list, const std::string& id, u16 revision = 0)
  {
    for (const auto& item : GameMods::GetItems(list, GAME, revision))
    {
      if (item.id == id)
        return item.state;
    }
    ADD_FAILURE() << "no item " << id;
    return GameMods::State::Available;
  }

  std::string m_old_user;
  std::string m_dir;
};
}  // namespace

TEST(GameModsParse, GoodAndBadEntries)
{
  const std::string good = Entry(
      "good", R"("kind":"codes","category":"fix","code_type":"gecko","lines":["04000000 00000001"],)"
              R"("revisions":[0],"verified":true,"settings":[{"section":"Video_Hacks","key":"Anything","value":"True"}])");
  const std::string bad_setting = Entry(
      "bad-setting", R"("kind":"settings","category":"fix","settings":[{"section":"Core","key":"EnableCheats","value":"True"}])");
  const std::string bad_line = Entry("bad-line", R"("kind":"codes","category":"fix","code_type":"gecko","lines":["0400 1"])");
  const std::string bad_section = Entry("bad-section", R"("kind":"settings","category":"fix","settings":[{"section":"Gecko","key":"a","value":"b"}])");
  const std::string unknown = Entry("unknown", R"("kind":"settings","category":"fix","settings":[{"section":"Core","key":"CPUThread","value":"True"}],"extra":1)");
  const std::string widescreen = Entry("wide", R"("kind":"settings","category":"widescreen","settings":[{"section":"Core","key":"MMU","value":"True"}])");
  const std::string not_https = Entry("riiv", R"("kind":"riivolution","category":"mod","xml":"riivolution/a.xml","source":{"type":"https","url":"http://example.com/a.zip"})");
  const std::string upper = Entry("Upper", R"("kind":"settings","category":"fix","settings":[{"section":"Core","key":"MMU","value":"True"}])");
  const std::string bad_game = Entry("bad-game", R"("kind":"settings","category":"fix","settings":[{"section":"Core","key":"MMU","value":"True"}])", "gfee01");
  const std::string onframe = Entry("frame", R"("kind":"codes","category":"fix","code_type":"onframe","lines":["0x80001234:dword:0x00000001"])");

  const auto parsed = Internal::ParseCatalog(
      GameMods::List::Mods,
      Catalog({good, bad_setting, bad_line, bad_section, unknown, widescreen, not_https, upper, bad_game, good, onframe}));
  ASSERT_TRUE(parsed);
  ASSERT_EQ(parsed->size(), 2u);  // good (the second one is a duplicate) and onframe
  EXPECT_EQ((*parsed)[0].id, "good");
  EXPECT_TRUE((*parsed)[0].verified);
  EXPECT_EQ((*parsed)[0].revisions, std::vector<u16>{0});
  EXPECT_EQ((*parsed)[1].id, "frame");

  EXPECT_FALSE(Internal::ParseCatalog(GameMods::List::Mods, "not json"));
  EXPECT_FALSE(Internal::ParseCatalog(GameMods::List::Mods, R"({"schema":2,"mods":[]})"));
  EXPECT_FALSE(Internal::ParseCatalog(GameMods::List::Textures, Catalog({}, "mods")));
  EXPECT_TRUE(Internal::ParseCatalog(GameMods::List::Textures, Catalog({}, "packs")));
}

TEST(GameModsParse, TextureEntries)
{
  const std::string pack = Entry(
      "pack", R"("source":{"type":"github_release","repo":"a/b","tag":"latest","asset_pattern":"*.zip"},)"
              R"("size":100,"format":"zip","layout":"single","textures":"png")");
  const std::string no_format = Entry("no-format", R"("source":{"type":"gamebanana","mod":1},"textures":"png")");
  const std::string link = Entry("link", R"("source":{"type":"link"})");
  const std::string http = Entry("http", R"("source":{"type":"https","url":"http://x.y/z"},"format":"zip","textures":"png")");
  const auto parsed = Internal::ParseCatalog(GameMods::List::Textures, Catalog({pack, no_format, link, http}, "packs"));
  ASSERT_TRUE(parsed);
  ASSERT_EQ(parsed->size(), 2u);
  EXPECT_TRUE((*parsed)[0].Downloads());
  EXPECT_FALSE((*parsed)[0].LinkOnly());
  EXPECT_TRUE((*parsed)[1].LinkOnly());
}

TEST(GameModsParse, Helpers)
{
  EXPECT_TRUE(Internal::GlobMatch("Name-*.zip", "name-1.2.ZIP"));
  EXPECT_FALSE(Internal::GlobMatch("Name-*.zip", "Name-1.7z"));
  EXPECT_TRUE(Internal::GlobMatch("riivolution/*.xml", "riivolution/a.xml"));
  EXPECT_EQ(Internal::SafeRelativePath("a\\b/./c"), "a/b/c");
  EXPECT_FALSE(Internal::SafeRelativePath("../a"));
  EXPECT_FALSE(Internal::SafeRelativePath("a/../../b"));
  EXPECT_FALSE(Internal::SafeRelativePath("/etc/passwd"));
  EXPECT_FALSE(Internal::SafeRelativePath("C:/x"));
  EXPECT_FALSE(Internal::SafeRelativePath(""));
}

TEST_F(GameModsTest, RevisionFilterAndOrder)
{
  const auto base = R"("kind":"settings","category":"fix","settings":[{"section":"Core","key":"MMU","value":"True"}])";
  SetCatalog(GameMods::List::Mods,
             Catalog({Entry("zeta", base), Entry("alpha", base), Entry("rev1", std::string(base) + R"(,"revisions":[1])"),
                      Entry("pick", std::string(base) + R"(,"recommended":true)"), Entry("other", base, "GALE01")}));
  // Without the built-in patches, which are there when Sys is.
  const auto get = [](u16 revision) {
    auto listed = GameMods::GetItems(GameMods::List::Mods, GAME, revision);
    std::erase_if(listed, [](const auto& item) { return item.category == "patch"; });
    return listed;
  };
  const auto items = get(0);
  ASSERT_EQ(items.size(), 3u);
  EXPECT_EQ(items[0].id, "pick");
  EXPECT_EQ(items[1].id, "alpha");
  EXPECT_EQ(items[2].id, "zeta");
  EXPECT_EQ(get(1).size(), 4u);
  EXPECT_TRUE(GameMods::GetItems(GameMods::List::Mods, "bad", 0).empty());
}

TEST_F(GameModsTest, CodesAndSettingsAreUndone)
{
  SetCatalog(GameMods::List::Mods,
             Catalog({Entry("wide", R"("kind":"codes","category":"widescreen","aspect":"16:9","code_type":"gecko",)"
                                    R"("lines":["04000000 00000001","04000004 00000002"],)"
                                    R"("settings":[{"section":"Video_Settings","key":"SuggestedAspectRatio","value":"1"},)"
                                    R"({"section":"Video_Hacks","key":"EFBToTextureEnable","value":"False"}])"),
                      Entry("ar", R"("kind":"codes","category":"fix","code_type":"ar","lines":["04000008 00000003"])"),
                      Entry("frame", R"("kind":"codes","category":"fix","code_type":"onframe","lines":["0x80001234:dword:0x00000001"])")}));
  WriteIni("[Video_Settings]\nSuggestedAspectRatio = 3\n[Video_Hacks]\nOther = 5\n[Gecko]\n$Mine [me]\n04000010 00000000\n[Gecko_Enabled]\n$Mine\n");

  ASSERT_TRUE(GameMods::SetEnabled(GameMods::List::Mods, GAME, "wide", true).ok);
  EXPECT_EQ(StateOf(GameMods::List::Mods, "wide"), GameMods::State::On);
  EXPECT_EQ(Value("Video_Settings", "SuggestedAspectRatio"), "1");
  EXPECT_EQ(Value("Video_Hacks", "EFBToTextureEnable"), "False");
  EXPECT_EQ(Value("Core", "EnableCheats"), "True");
  {
    auto ini = Ini();
    std::vector<std::string> lines;
    ini.GetLines("Gecko", &lines);
    ASSERT_GE(lines.size(), 5u);
    EXPECT_EQ(lines[0], "$Mine [me]");
    EXPECT_EQ(lines[2], "$Name wide [Someone]");
    ini.GetLines("Gecko_Enabled", &lines);
    EXPECT_EQ(lines, (std::vector<std::string>{"$Mine", "$Name wide"}));
  }
  // A second mod needs cheats on as well: they stay on until the last one goes.
  ASSERT_TRUE(GameMods::SetEnabled(GameMods::List::Mods, GAME, "ar", true).ok);
  ASSERT_TRUE(GameMods::SetEnabled(GameMods::List::Mods, GAME, "frame", true).ok);
  ASSERT_TRUE(GameMods::SetEnabled(GameMods::List::Mods, GAME, "wide", false).ok);
  EXPECT_EQ(StateOf(GameMods::List::Mods, "wide"), GameMods::State::Off);
  EXPECT_EQ(Value("Core", "EnableCheats"), "True");
  EXPECT_EQ(Value("Video_Settings", "SuggestedAspectRatio"), "3");
  EXPECT_EQ(Value("Video_Hacks", "EFBToTextureEnable"), "<none>");
  EXPECT_EQ(Value("Video_Hacks", "Other"), "5");
  {
    auto ini = Ini();
    std::vector<std::string> lines;
    ini.GetLines("Gecko", &lines);
    EXPECT_EQ(lines, (std::vector<std::string>{"$Mine [me]", "04000010 00000000"}));
    ini.GetLines("ActionReplay_Enabled", &lines);
    EXPECT_EQ(lines, std::vector<std::string>{"$Name ar"});
    ini.GetLines("OnFrame_Enabled", &lines);
    EXPECT_EQ(lines, std::vector<std::string>{"$Name frame"});
  }
  ASSERT_TRUE(GameMods::SetEnabled(GameMods::List::Mods, GAME, "ar", false).ok);
  ASSERT_TRUE(GameMods::SetEnabled(GameMods::List::Mods, GAME, "frame", false).ok);
  EXPECT_EQ(Value("Core", "EnableCheats"), "<none>");
  EXPECT_EQ(StateOf(GameMods::List::Mods, "frame"), GameMods::State::Off);
  std::vector<std::string> lines;
  Ini().GetLines("ActionReplay", &lines);
  EXPECT_TRUE(lines.empty());
}

TEST_F(GameModsTest, PlayersOwnCodeAndSettingStay)
{
  SetCatalog(GameMods::List::Mods,
             Catalog({Entry("code", R"("kind":"codes","category":"fix","code_type":"gecko","lines":["04000000 00000001"],)"
                                    R"("settings":[{"section":"Core","key":"MMU","value":"True"}])")}));
  // The player has the same code, switched off, and EnableCheats on already.
  WriteIni("[Core]\nEnableCheats = True\n[Gecko]\n$Name code [Someone]\n04000000 00000001\n");
  ASSERT_TRUE(GameMods::SetEnabled(GameMods::List::Mods, GAME, "code", true).ok);
  EXPECT_EQ(StateOf(GameMods::List::Mods, "code"), GameMods::State::On);
  // The player changes a setting while the mod is on: it is theirs now.
  {
    auto ini = Ini();
    ini.GetOrCreateSection("Core")->Set("MMU", std::string("False"));
    ini.Save(File::GetUserPath(D_GAMESETTINGS_IDX) + GAME + ".ini");
  }
  ASSERT_TRUE(GameMods::SetEnabled(GameMods::List::Mods, GAME, "code", false).ok);
  EXPECT_EQ(Value("Core", "MMU"), "False");
  EXPECT_EQ(Value("Core", "EnableCheats"), "True");
  auto ini = Ini();
  std::vector<std::string> lines;
  ini.GetLines("Gecko", &lines);
  EXPECT_EQ(lines.size(), 2u);  // the player's code is still there
  EXPECT_FALSE(ini.Exists("Gecko_Enabled", "$Name code"));
  EXPECT_EQ(StateOf(GameMods::List::Mods, "code"), GameMods::State::Off);

  // A different code under the same name is refused.
  SetCatalog(GameMods::List::Mods,
             Catalog({Entry("code", R"("kind":"codes","category":"fix","code_type":"gecko","lines":["04000000 00000009"])")}));
  const auto result = GameMods::SetEnabled(GameMods::List::Mods, GAME, "code", true);
  EXPECT_FALSE(result.ok);
  EXPECT_FALSE(result.error.empty());
}

TEST_F(GameModsTest, BuiltinCodeNeedsTheCode)
{
  SetCatalog(GameMods::List::Mods,
             Catalog({Entry("builtin", R"("kind":"builtin","category":"fix","code_type":"gecko","code_name":"No Such Code")")}));
  EXPECT_FALSE(GameMods::SetEnabled(GameMods::List::Mods, GAME, "builtin", true).ok);
  EXPECT_FALSE(GameMods::SetEnabled(GameMods::List::Mods, GAME, "missing", true).ok);
}

TEST_F(GameModsTest, ZipRefusesUnsafeNames)
{
  const std::string zip = m_dir + "/ok.zip";
  ASSERT_TRUE(File::WriteStringToFile(zip, MakeZip({{"a/", ""}, {"a/b.txt", "hello"}, {"c.txt", "x"}})));
  std::atomic_bool cancel{false};
  ASSERT_EQ(Internal::ExtractZip(zip, m_dir + "/out", cancel), "");
  std::string content;
  ASSERT_TRUE(File::ReadFileToString(m_dir + "/out/a/b.txt", content));
  EXPECT_EQ(content, "hello");

  for (const char* name : {"../evil.txt", "a/../../evil.txt", "/abs/evil.txt", "..\\evil.txt"})
  {
    const std::string bad = m_dir + "/bad.zip";
    ASSERT_TRUE(File::WriteStringToFile(bad, MakeZip({{"fine.txt", "x"}, {name, "evil"}})));
    EXPECT_NE(Internal::ExtractZip(bad, m_dir + "/bad-out", cancel), "") << name;
    EXPECT_FALSE(File::Exists(m_dir + "/evil.txt")) << name;
    EXPECT_FALSE(File::Exists(m_dir + "/bad-out/fine.txt")) << "nothing is written from a bad archive";
  }

  ASSERT_TRUE(File::WriteStringToFile(m_dir + "/junk.bin", "not an archive at all"));
  EXPECT_NE(Internal::ExtractArchive(m_dir + "/junk.bin", m_dir + "/junk-out", cancel), "");
}

// LZMA2: Pack/pack.txt and Pack/files/text.txt.
constexpr u8 SEVEN_ZIP[] = {
    0x37, 0x7a, 0xbc, 0xaf, 0x27, 0x1c, 0x00, 0x03, 0x47, 0x61, 0x80, 0x1a, 0xb3, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x1c, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x61, 0xf9, 0x2f, 0x0c,
    0xe0, 0x01, 0x46, 0x00, 0x18, 0x5d, 0x00, 0x30, 0x88, 0x0a, 0x06, 0x53, 0xdb, 0x1c, 0xe8, 0x8d,
    0x1a, 0x29, 0x31, 0xd3, 0x02, 0x25, 0xa6, 0xab, 0x03, 0xbd, 0xa9, 0xe7, 0x7f, 0x60, 0x00, 0x00,
    0xe0, 0x01, 0x13, 0x00, 0x8b, 0x5d, 0x00, 0x00, 0x81, 0x33, 0x07, 0xae, 0x0f, 0xd0, 0x0e, 0xb0,
    0x3c, 0x9f, 0x3f, 0x47, 0x41, 0x0b, 0xa7, 0x31, 0x4d, 0x00, 0x1f, 0xa7, 0x0f, 0x72, 0xdb, 0x20,
    0x99, 0x50, 0x2f, 0x2c, 0xbb, 0xe4, 0x59, 0x3a, 0xba, 0xf7, 0xf5, 0xba, 0x4a, 0x24, 0x06, 0x75,
    0x70, 0xbb, 0x87, 0x27, 0xc8, 0x2c, 0xe2, 0x21, 0x76, 0x3a, 0x2e, 0x2c, 0xfe, 0x75, 0x02, 0x46,
    0x3c, 0x09, 0x5b, 0x3a, 0x03, 0xd8, 0x47, 0xe5, 0x16, 0x86, 0xad, 0xf5, 0xca, 0x9b, 0x4b, 0x31,
    0x3e, 0x59, 0x8b, 0x94, 0xce, 0xb7, 0x07, 0xdd, 0x8a, 0x79, 0x0f, 0x70, 0xc1, 0x39, 0xd2, 0xef,
    0x8e, 0x87, 0xe7, 0x2b, 0x07, 0x0b, 0x0d, 0x25, 0xf3, 0xb5, 0x80, 0xef, 0xaa, 0xdd, 0xa3, 0x9d,
    0x92, 0x73, 0x22, 0x50, 0x10, 0x2b, 0x04, 0x61, 0x06, 0x1d, 0xcf, 0x9c, 0x43, 0x2e, 0x16, 0x24,
    0x3d, 0xd5, 0xfc, 0x39, 0xd7, 0xb4, 0x68, 0x2d, 0x51, 0x2e, 0xe2, 0x68, 0x6a, 0x80, 0xd8, 0x00,
    0x00, 0x00, 0x00, 0x17, 0x06, 0x20, 0x01, 0x09, 0x80, 0x93, 0x00, 0x07, 0x0b, 0x01, 0x00, 0x01,
    0x21, 0x21, 0x01, 0x16, 0x0c, 0x81, 0x14, 0x0a, 0x01, 0x3d, 0xd6, 0x09, 0xad, 0x00, 0x00,
};
// ../pack.txt.
constexpr u8 UNSAFE_SEVEN_ZIP[] = {
    0x37, 0x7a, 0xbc, 0xaf, 0x27, 0x1c, 0x00, 0x03, 0x6b, 0xd4, 0x98, 0x68, 0x0b, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x68, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xbd, 0x63,
    0xf2, 0xdd, 0x01, 0x00, 0x06, 0x61, 0x20, 0x70, 0x61, 0x63, 0x6b, 0x0a, 0x00, 0x01, 0x04,
    0x06, 0x00, 0x01, 0x09, 0x0b, 0x00, 0x07, 0x0b, 0x01, 0x00, 0x01, 0x21, 0x21, 0x01, 0x16,
    0x0c, 0x07, 0x00, 0x08, 0x0a, 0x01, 0xbb, 0xc3, 0x04, 0xe1, 0x00, 0x00, 0x05, 0x01, 0x11,
    0x19, 0x00, 0x2e, 0x00, 0x2e, 0x00, 0x2f, 0x00, 0x70, 0x00, 0x61, 0x00, 0x63, 0x00, 0x6b,
    0x00, 0x2e, 0x00, 0x74, 0x00, 0x78, 0x00, 0x74, 0x00, 0x00, 0x00, 0x14, 0x0a, 0x01, 0x00,
    0x8d, 0xb4, 0x38, 0x4b, 0xef, 0x98, 0xdd, 0x01, 0x12, 0x0a, 0x01, 0x00, 0x8d, 0xb4, 0x38,
    0x4b, 0xef, 0x98, 0xdd, 0x01, 0x13, 0x0a, 0x01, 0x00, 0xee, 0xb1, 0x38, 0x4b, 0xef, 0x98,
    0xdd, 0x01, 0x15, 0x06, 0x01, 0x00, 0x20, 0x80, 0xa4, 0x81, 0x00, 0x00,
};
// Of libarchive's own tests (BSD 2-Clause): helloworld.txt.
constexpr u8 RAR[] = {
    0x52, 0x61, 0x72, 0x21, 0x1a, 0x07, 0x01, 0x00, 0x33, 0x92, 0xb5, 0xe5, 0x0a, 0x01, 0x05, 0x06,
    0x00, 0x05, 0x01, 0x01, 0x80, 0x80, 0x00, 0x38, 0x30, 0x06, 0x63, 0x2c, 0x02, 0x03, 0x0b, 0x9d,
    0x00, 0x04, 0x9d, 0x00, 0xa4, 0x83, 0x02, 0xb4, 0x43, 0xa0, 0x95, 0x80, 0x00, 0x01, 0x0e, 0x68,
    0x65, 0x6c, 0x6c, 0x6f, 0x77, 0x6f, 0x72, 0x6c, 0x64, 0x2e, 0x74, 0x78, 0x74, 0x0a, 0x03, 0x13,
    0x7e, 0x0e, 0xab, 0x5b, 0x56, 0xe9, 0x0e, 0x1a, 0x68, 0x65, 0x6c, 0x6c, 0x6f, 0x20, 0x6c, 0x69,
    0x62, 0x61, 0x72, 0x63, 0x68, 0x69, 0x76, 0x65, 0x20, 0x74, 0x65, 0x73, 0x74, 0x20, 0x73, 0x75,
    0x69, 0x74, 0x65, 0x21, 0x0a, 0x1d, 0x77, 0x56, 0x51, 0x03, 0x05, 0x04, 0x00,
};
// The same: file.txt, and hardlink.txt that is a link to it.
constexpr u8 RAR_WITH_LINK[] = {
    0x52, 0x61, 0x72, 0x21, 0x1a, 0x07, 0x01, 0x00, 0x33, 0x92, 0xb5, 0xe5, 0x0a, 0x01, 0x05, 0x06,
    0x00, 0x05, 0x01, 0x01, 0x80, 0x80, 0x00, 0x6b, 0xa4, 0xc4, 0x78, 0x1e, 0x02, 0x02, 0x85, 0x00,
    0x06, 0x85, 0x00, 0xa4, 0x83, 0x02, 0x38, 0x8d, 0xb7, 0x5c, 0x21, 0x17, 0x93, 0x7d, 0x80, 0x00,
    0x01, 0x08, 0x66, 0x69, 0x6c, 0x65, 0x2e, 0x74, 0x78, 0x74, 0x31, 0x32, 0x33, 0x34, 0x0a, 0xed,
    0x88, 0x02, 0xd1, 0x2e, 0x02, 0x03, 0x0d, 0x00, 0x06, 0x05, 0xa4, 0x83, 0x02, 0x38, 0x8d, 0xb7,
    0x5c, 0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x01, 0x0c, 0x68, 0x61, 0x72, 0x64, 0x6c, 0x69, 0x6e,
    0x6b, 0x2e, 0x74, 0x78, 0x74, 0x0c, 0x05, 0x04, 0x00, 0x08, 0x66, 0x69, 0x6c, 0x65, 0x2e, 0x74,
    0x78, 0x74, 0x1d, 0x77, 0x56, 0x51, 0x03, 0x05, 0x04, 0x00,
};

TEST_F(GameModsTest, SevenZipAndRar)
{
  const std::atomic_bool cancel{false};
  const auto extract = [&](std::span<const u8> archive, const std::string& dir) {
    const std::string path = m_dir + "/archive";
    File::IOFile file(path, "wb");
    EXPECT_TRUE(file.WriteBytes(archive.data(), archive.size()));
    file.Close();
    return Internal::ExtractArchive(path, m_dir + "/" + dir, cancel);
  };
  const auto read = [&](const std::string& path) {
    std::string text;
    EXPECT_TRUE(File::ReadFileToString(m_dir + "/" + path, text)) << path;
    return text;
  };

  const std::string error = extract(SEVEN_ZIP, "7z");
  if (error.find("bsdtar, which is not installed") != std::string::npos)
    GTEST_SKIP() << error;
  ASSERT_EQ(error, "");
  EXPECT_EQ(read("7z/Pack/pack.txt"), "a pack\n");
  std::string text;
  for (int i = 0; i < 40; ++i)
    text += "Boto VR ";
  EXPECT_EQ(read("7z/Pack/files/text.txt"), text);

  ASSERT_EQ(extract(RAR, "rar"), "");
  EXPECT_EQ(read("rar/helloworld.txt"), "hello libarchive test suite!\n");

  EXPECT_NE(extract(UNSAFE_SEVEN_ZIP, "a/b/unsafe"), "");
  EXPECT_FALSE(File::Exists(m_dir + "/a/b/pack.txt"));
  EXPECT_NE(extract(std::span(SEVEN_ZIP).first(150), "damaged"), "");
#if defined(_WIN32)
  // (bsdtar makes the second name of the same file.)
  EXPECT_NE(extract(RAR_WITH_LINK, "link"), "");
#endif
}

TEST_F(GameModsTest, TexturePackOnAndOff)
{
  SetCatalog(GameMods::List::Textures,
             Catalog({Entry("pack", R"("source":{"type":"https","url":"https://example.com/a.zip"},"format":"zip","textures":"png")")},
                     "packs"));
  EXPECT_EQ(StateOf(GameMods::List::Textures, "pack"), GameMods::State::Available);
  EXPECT_FALSE(GameMods::SetEnabled(GameMods::List::Textures, GAME, "pack", true).ok);

  const std::string zip = m_dir + "/pack.zip";
  ASSERT_TRUE(File::WriteStringToFile(
      zip, MakeZip({{"Wrapper/", ""}, {"Wrapper/gameids/", ""}, {"Wrapper/gameids/GFEE01.txt", ""},
                    {"Wrapper/gameids/GFEP01.txt", ""}, {"Wrapper/tex1_64x64_abcd_9.png", "png"}})));
  std::atomic_bool cancel{false};
  const std::string work = Internal::WorkDir(GameMods::List::Textures, "pack");
  ASSERT_EQ(Internal::ExtractZip(zip, work, cancel), "");
  const auto entries = Internal::LoadEntries(GameMods::List::Textures);
  ASSERT_EQ(entries.size(), 1u);
  ASSERT_EQ(Internal::FinishTexturePack(work, entries[0]), "");
  EXPECT_FALSE(File::Exists(work));

  const std::string dir = Internal::TextureDir("pack");
  EXPECT_TRUE(File::Exists(dir + "/tex1_64x64_abcd_9.png"));  // the wrapper is gone
  EXPECT_FALSE(File::Exists(dir + "/gameids/GFEE01.txt"));    // nothing is on yet
  EXPECT_TRUE(File::Exists(dir + "/gameids/GFEE01.off"));
  EXPECT_EQ(StateOf(GameMods::List::Textures, "pack"), GameMods::State::Off);

  WriteIni("[Video_Settings]\nHiresTextures = False\n");
  ASSERT_TRUE(GameMods::SetEnabled(GameMods::List::Textures, GAME, "pack", true).ok);
  EXPECT_TRUE(File::Exists(dir + "/gameids/GFEE01.txt"));
  EXPECT_FALSE(File::Exists(dir + "/gameids/GFEP01.txt"));
  EXPECT_EQ(Value("Video_Settings", "HiresTextures"), "True");
  EXPECT_EQ(StateOf(GameMods::List::Textures, "pack"), GameMods::State::On);

  ASSERT_TRUE(GameMods::SetEnabled(GameMods::List::Textures, GAME, "pack", false).ok);
  EXPECT_FALSE(File::Exists(dir + "/gameids/GFEE01.txt"));
  EXPECT_EQ(Value("Video_Settings", "HiresTextures"), "False");  // the player's own value is back
  EXPECT_EQ(StateOf(GameMods::List::Textures, "pack"), GameMods::State::Off);

  ASSERT_TRUE(GameMods::Remove(GameMods::List::Textures, GAME, "pack").ok);
  EXPECT_FALSE(File::Exists(dir));
  EXPECT_EQ(StateOf(GameMods::List::Textures, "pack"), GameMods::State::Available);
}

TEST_F(GameModsTest, RiivolutionList)
{
  SetCatalog(GameMods::List::Mods,
             Catalog({Entry("riiv", R"("kind":"riivolution","category":"mod","xml":"riivolution/*.xml",)"
                                    R"("source":{"type":"https","url":"https://example.com/a.zip"})")}));
  EXPECT_TRUE(GameMods::GetEnabledRiivolutionXmls(GAME).empty());
  EXPECT_EQ(StateOf(GameMods::List::Mods, "riiv"), GameMods::State::Available);
  EXPECT_FALSE(GameMods::SetEnabled(GameMods::List::Mods, GAME, "riiv", true).ok);

  const std::string zip = m_dir + "/mod.zip";
  ASSERT_TRUE(File::WriteStringToFile(zip, MakeZip({{"riivolution/mod.xml", "<wiidisc/>"}, {"files/a.bin", "x"}})));
  std::atomic_bool cancel{false};
  const std::string work = Internal::WorkDir(GameMods::List::Mods, "riiv");
  ASSERT_EQ(Internal::ExtractZip(zip, work, cancel), "");
  ASSERT_EQ(Internal::FinishRiivolution(work, Internal::LoadEntries(GameMods::List::Mods)[0]), "");
  EXPECT_EQ(StateOf(GameMods::List::Mods, "riiv"), GameMods::State::Off);
  EXPECT_TRUE(GameMods::GetEnabledRiivolutionXmls(GAME).empty());

  ASSERT_TRUE(GameMods::SetEnabled(GameMods::List::Mods, GAME, "riiv", true).ok);
  EXPECT_EQ(StateOf(GameMods::List::Mods, "riiv"), GameMods::State::On);
  EXPECT_EQ(GameMods::GetEnabledRiivolutionXmls(GAME),
            std::vector<std::string>{Internal::RiivolutionDir("riiv") + "/riivolution/mod.xml"});
  EXPECT_TRUE(GameMods::GetEnabledRiivolutionXmls("GALE01").empty());

  ASSERT_TRUE(GameMods::SetEnabled(GameMods::List::Mods, GAME, "riiv", false).ok);
  EXPECT_TRUE(GameMods::GetEnabledRiivolutionXmls(GAME).empty());
  // A bad XML must not stop a boot: the patches list is simply empty.
  ASSERT_TRUE(GameMods::SetEnabled(GameMods::List::Mods, GAME, "riiv", true).ok);
  EXPECT_TRUE(Internal::GetRiivolutionPatches(GAME, 0, 0).empty());
}

TEST_F(GameModsTest, NothingRunsWithoutStart)
{
  EXPECT_EQ(GameMods::GetProgress().phase, GameMods::Progress::Phase::Idle);
  EXPECT_FALSE(GameMods::StartInstall(GameMods::List::Mods, GAME, "missing"));
  GameMods::CancelInstall();
  GameMods::Shutdown();
  GameMods::Shutdown();
}

TEST_F(GameModsTest, SeparateArchivesAreMerged)
{
  std::atomic_bool cancel{false};
  const auto unpack = [&](const std::string& name, const std::vector<std::pair<std::string, std::string>>& files) {
    ASSERT_TRUE(File::WriteStringToFile(m_dir + "/" + name + ".zip", MakeZip(files)));
    ASSERT_EQ(Internal::ExtractZip(m_dir + "/" + name + ".zip", m_dir + "/w/" + name, cancel), "");
  };
  // Different wrappers: each loses its own.
  unpack("p0", {{"Main/", ""}, {"Main/a/", ""}, {"Main/a/1.dds", "1"}, {"Main/a/same.dds", "old"}});
  unpack("p1", {{"Extra Part/", ""}, {"Extra Part/a/", ""}, {"Extra Part/a/2.dds", "2"}, {"Extra Part/a/same.dds", "new"}});
  ASSERT_EQ(Internal::MergeParts({m_dir + "/w/p0", m_dir + "/w/p1"}, m_dir + "/m1", true), "");
  std::string content;
  EXPECT_TRUE(File::Exists(m_dir + "/m1/1.dds"));  // the chain of wrapper folders is gone
  EXPECT_TRUE(File::Exists(m_dir + "/m1/2.dds"));
  ASSERT_TRUE(File::ReadFileToString(m_dir + "/m1/same.dds", content));
  EXPECT_EQ(content, "new");  // later files win

  // Paths that already line up are left alone.
  unpack("q0", {{"x/", ""}, {"x/1.dds", "1"}});
  unpack("q1", {{"x/", ""}, {"x/2.dds", "2"}});
  ASSERT_EQ(Internal::MergeParts({m_dir + "/w/q0", m_dir + "/w/q1"}, m_dir + "/m2", true), "");
  EXPECT_TRUE(File::Exists(m_dir + "/m2/x/1.dds"));
  EXPECT_TRUE(File::Exists(m_dir + "/m2/x/2.dds"));
}

TEST(GameModsSys, ShippedCatalogueHasNoBadEntries)
{
  if (!File::Exists(File::GetSysDirectory() + "GameMods/mods.json"))
    GTEST_SKIP() << "the Sys folder is not where this binary looks";
  for (const auto list : {GameMods::List::Mods, GameMods::List::Textures})
  {
    const bool mods = list == GameMods::List::Mods;
    std::string text;
    ASSERT_TRUE(File::ReadFileToString(File::GetSysDirectory() + "GameMods/" + (mods ? "mods.json" : "textures.json"), text));
    picojson::value root;
    ASSERT_TRUE(picojson::parse(root, text).empty());
    const size_t expected = root.get<picojson::object>().at(mods ? "mods" : "packs").get<picojson::array>().size();
    const auto parsed = Internal::ParseCatalog(list, text);
    ASSERT_TRUE(parsed);
    EXPECT_EQ(parsed->size(), expected);
  }
}

namespace
{
constexpr const char* OPTION_XML = R"(<wiidisc version="1">
  <id game="GFE"/>
  <options>
    <section name="Sec">
      <option name="Pack">
        <choice name="One"><patch id="p1"/></choice>
        <choice name="Two"><patch id="p2"/></choice>
      </option>
      <option name="Other">
        <choice name="On"><patch id="p3"/></choice>
      </option>
    </section>
  </options>
  <patch id="p1"><memory offset="0x80001000" value="01"/></patch>
  <patch id="p2"><memory offset="0x80002000" value="02"/></patch>
  <patch id="p3"><memory offset="0x80003000" value="03"/></patch>
</wiidisc>)";

std::vector<std::string> PatchIds(const std::vector<DiscIO::Riivolution::Patch>& patches)
{
  std::vector<std::string> ids;
  for (const auto& p : patches)
    ids.push_back(p.m_id);
  return ids;
}
}  // namespace

TEST_F(GameModsTest, RiivolutionOptionsParse)
{
  const std::string base = R"("kind":"riivolution","category":"mod","xml":"riivolution/a.xml",)"
                           R"("source":{"type":"https","url":"https://example.com/a.zip"})";
  const auto parse = [&](const std::string& extra) {
    return Internal::ParseCatalog(GameMods::List::Mods, Catalog({Entry("riiv", base + extra)}));
  };

  EXPECT_TRUE(parse("")->at(0).riivolution_options.empty());
  const auto good = parse(R"(,"riivolution_options":[{"section":"S","option":"Pack","choice":1},)"
                          R"({"section":"S","option":"Off","choice":0}])");
  ASSERT_TRUE(good);
  ASSERT_EQ(good->size(), 1u);
  const std::vector<Internal::RiivolutionOption> expected{{"S", "Pack", 1}, {"S", "Off", 0}};
  EXPECT_EQ(good->at(0).riivolution_options, expected);

  for (const char* bad : {R"(,"riivolution_options":"x")", R"(,"riivolution_options":[1])",
                          R"(,"riivolution_options":[{"section":"","option":"P","choice":1}])",
                          R"(,"riivolution_options":[{"section":"S","option":"","choice":1}])",
                          R"(,"riivolution_options":[{"section":"S","option":"P"}])",
                          R"(,"riivolution_options":[{"section":"S","option":"P","choice":-1}])",
                          R"(,"riivolution_options":[{"section":"S","option":"P","choice":1.5}])",
                          R"(,"riivolution_options":[{"section":"S","option":"P","choice":"1"}])",
                          R"(,"riivolution_options":[{"section":"S","option":"P","choice":1,"x":2}])"})
  {
    EXPECT_FALSE(parse(bad)->size()) << bad;
  }
  // size: Riivolution downloads only.
  EXPECT_EQ(parse(R"(,"size":5635584227)")->at(0).size, 5635584227u);
  EXPECT_TRUE(parse(R"(,"size":"big")")->empty());
  const auto sized_code = Internal::ParseCatalog(
      GameMods::List::Mods,
      Catalog({Entry("c", R"("kind":"codes","category":"fix","code_type":"gecko","lines":["04000000 00000001"],)"
                          R"("size":5)")}));
  EXPECT_TRUE(sized_code->empty());
  // Only Riivolution entries take the field.
  const auto codes = Internal::ParseCatalog(
      GameMods::List::Mods,
      Catalog({Entry("c", R"("kind":"codes","category":"fix","code_type":"gecko","lines":["04000000 00000001"],)"
                          R"("riivolution_options":[{"section":"S","option":"P","choice":1}])")}));
  EXPECT_TRUE(codes->empty());
}

TEST_F(GameModsTest, RiivolutionOptionsSelectPatches)
{
  const std::string dir = m_dir + "/opt/riivolution";
  ASSERT_TRUE(File::CreateFullPath(dir + "/x"));
  ASSERT_TRUE(File::WriteStringToFile(dir + "/a.xml", OPTION_XML));
  const auto run = [&](std::vector<DiscIO::GameModDescriptorRiivolutionPatchOption> options) {
    DiscIO::GameModDescriptorRiivolution descriptor;
    descriptor.patches.push_back({dir + "/a.xml", m_dir + "/opt", std::move(options)});
    return PatchIds(DiscIO::Riivolution::GenerateRiivolutionPatchesFromGameModDescriptor(descriptor, GAME,
                                                                                         0, 0));
  };
  EXPECT_TRUE(run({}).empty());
  EXPECT_EQ(run({{"Sec", "", "Pack", 1}}), std::vector<std::string>{"p1"});
  EXPECT_EQ(run({{"Sec", "", "Pack", 2}}), std::vector<std::string>{"p2"});
  EXPECT_EQ(run({{"Sec", "", "Pack", 1}, {"Sec", "", "Other", 1}}), (std::vector<std::string>{"p1", "p3"}));
  EXPECT_TRUE(run({{"Sec", "", "Pack", 0}}).empty());
  EXPECT_TRUE(run({{"Nope", "", "Pack", 1}}).empty());  // wrong section
}

// The options travel from the catalogue entry through the state file to the boot.
TEST_F(GameModsTest, RiivolutionOptionsReachTheBoot)
{
  const std::string base = R"("kind":"riivolution","category":"mod","xml":"riivolution/*.xml",)"
                           R"("source":{"type":"https","url":"https://example.com/a.zip"})";
  const std::string catalog =
      Catalog({Entry("with", base + R"(,"riivolution_options":[{"section":"Sec","option":"Pack","choice":2}])"),
               Entry("without", base)});
  SetCatalog(GameMods::List::Mods, catalog);
  const auto install = [&](const std::string& id) {
    const std::string dir = Internal::RiivolutionDir(id) + "/riivolution";
    ASSERT_TRUE(File::CreateFullPath(dir + "/x"));
    ASSERT_TRUE(File::WriteStringToFile(dir + "/a.xml", OPTION_XML));
  };
  install("with");
  install("without");

  // No options: as before, nothing is switched on.
  ASSERT_TRUE(GameMods::SetEnabled(GameMods::List::Mods, GAME, "without", true).ok);
  EXPECT_TRUE(Internal::GetRiivolutionPatches(GAME, 0, 0).empty());
  ASSERT_TRUE(GameMods::SetEnabled(GameMods::List::Mods, GAME, "without", false).ok);

  ASSERT_TRUE(GameMods::SetEnabled(GameMods::List::Mods, GAME, "with", true).ok);
  EXPECT_EQ(PatchIds(Internal::GetRiivolutionPatches(GAME, 0, 0)), std::vector<std::string>{"p2"});

  // The catalogue changing or vanishing does not change what was switched on (state file).
  SetCatalog(GameMods::List::Mods, Catalog({}));
  EXPECT_EQ(PatchIds(Internal::GetRiivolutionPatches(GAME, 0, 0)), std::vector<std::string>{"p2"});

  SetCatalog(GameMods::List::Mods, catalog);
  ASSERT_TRUE(GameMods::SetEnabled(GameMods::List::Mods, GAME, "with", false).ok);
  EXPECT_TRUE(Internal::GetRiivolutionPatches(GAME, 0, 0).empty());
}

// A patch that Sys has on by default, switched as the Mods tab does and read as a boot does.
TEST_F(GameModsTest, BuiltInPatchesAreListed)
{
  if (!File::Exists(File::GetSysDirectory() + "GameMods/mods.json"))
    GTEST_SKIP() << "the Sys folder is not where this binary looks";
  const std::string game = "GFEE01";
  const std::string id = "patch-gpu-hang-watchdog-off";
  const auto state = [&] {
    for (const auto& item : GameMods::GetItems(GameMods::List::Mods, game, 0))
    {
      if (item.id == id)
        return item.state;
    }
    return GameMods::State::Available;
  };
  const auto boots_with_it = [&] {
    std::vector<PatchEngine::Patch> patches;
    PatchEngine::LoadPatchSection("OnFrame", &patches, SConfig::LoadDefaultGameIni(game, 0),
                                  SConfig::LoadLocalGameIni(game, 0));
    return std::ranges::any_of(patches, [](const auto& p) { return p.enabled; });
  };
  EXPECT_EQ(state(), GameMods::State::On);
  EXPECT_TRUE(boots_with_it());
  EXPECT_TRUE(GameMods::SetEnabled(GameMods::List::Mods, game, id, false).ok);
  EXPECT_EQ(state(), GameMods::State::Off);
  EXPECT_FALSE(boots_with_it());
  EXPECT_TRUE(GameMods::SetEnabled(GameMods::List::Mods, game, id, true).ok);
  EXPECT_EQ(state(), GameMods::State::On);
  EXPECT_TRUE(boots_with_it());
  EXPECT_FALSE(GameMods::SetEnabled(GameMods::List::Mods, game, "patch-none", true).ok);
}

// Cemu's packs: one download for all Wii U games, and gone from the list once it is here.
TEST_F(GameModsTest, WiiUGraphicPacks)
{
  const std::string game = WiiU::GetModsID(0x0005000010145c00);
  EXPECT_EQ(game, "0005000010145c00");
  EXPECT_EQ(WiiU::ParseModsID(game), 0x0005000010145c00u);
  for (const char* const other : {"", "RMCE01", "NSME", "WUP-ARDE", "0001000010145c00", "0005000010145c0x"})
    EXPECT_FALSE(WiiU::ParseModsID(other)) << other;

  const Internal::Entry& entry = Internal::GetGraphicPacksEntry();
  EXPECT_TRUE(entry.Downloads());
  EXPECT_FALSE(entry.LinkOnly());
  EXPECT_FALSE(Internal::HasGraphicPacks());
  auto items = GameMods::GetItems(GameMods::List::Mods, game, 0);
  ASSERT_EQ(items.size(), 1u);
  EXPECT_EQ(items[0].id, entry.id);
  EXPECT_EQ(items[0].state, GameMods::State::Available);
  EXPECT_TRUE(items[0].downloads);
  EXPECT_TRUE(GameMods::GetItems(GameMods::List::Textures, game, 0).empty());

  const std::string unpacked = m_dir + "/unpacked";
  File::CreateFullPath(unpacked + "/Game/Graphics/");
  EXPECT_NE(Internal::FinishGraphicPacks(unpacked, entry), "");
  EXPECT_FALSE(Internal::HasGraphicPacks());
  ASSERT_TRUE(File::WriteStringToFile(unpacked + "/Game/Graphics/rules.txt", "[Definition]\n"));
  ASSERT_EQ(Internal::FinishGraphicPacks(unpacked, entry), "");
  EXPECT_TRUE(Internal::HasGraphicPacks());
  EXPECT_TRUE(File::Exists(WiiU::GetDownloadedPacksDir() + "/Game/Graphics/rules.txt"));
  EXPECT_TRUE(GameMods::GetItems(GameMods::List::Mods, game, 0).empty());
  // Of an older version of Boto.
  ASSERT_TRUE(File::WriteStringToFile(WiiU::GetDownloadedPacksDir() + "/version.txt", "1"));
  EXPECT_EQ(GameMods::GetItems(GameMods::List::Mods, game, 0).size(), 1u);
}

// The real download, and Cemu's reading of it where libboto-wiiu is beside this program. On its
// own: Cemu keeps the first folder it is given.
TEST_F(GameModsTest, WiiUGraphicPacksForReal)
{
  if (!std::getenv("BOTOVR_GRAPHIC_PACKS_TEST"))
    GTEST_SKIP() << "BOTOVR_GRAPHIC_PACKS_TEST is not set";
  const std::string game = WiiU::GetModsID(0x0005000010145c00);
  const auto get = [&] { return GameMods::GetItems(GameMods::List::Mods, game, 0); };
  ASSERT_TRUE(GameMods::StartInstall(GameMods::List::Mods, game, get()[0].id));
  using Phase = GameMods::Progress::Phase;
  GameMods::Progress progress;
  int last = 0;
  do
  {
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    progress = GameMods::GetProgress();
    if (progress.Percent() != std::exchange(last, progress.Percent()))
      std::cout << static_cast<int>(progress.phase) << ": " << last << "%\n";
  } while (progress.phase == Phase::Downloading || progress.phase == Phase::Unpacking);
  Internal::StopWorkers();
  ASSERT_EQ(progress.phase, Phase::Done) << progress.error;
  if (!WiiU::GetLibraryError().empty())
    GTEST_SKIP() << WiiU::GetLibraryError();

  auto items = get();
  ASSERT_EQ(items.size(), 8u);
  EXPECT_EQ(items[0].name, "Resolution");
  EXPECT_EQ(items[0].state, GameMods::State::Off);
  ASSERT_EQ(items[0].choices.size(), 1u);
  EXPECT_TRUE(GameMods::SetEnabled(GameMods::List::Mods, game, items[0].id, true).ok);
  EXPECT_TRUE(GameMods::SetChoice(game, items[0].id, "", "2560x1440").ok);
  EXPECT_FALSE(GameMods::SetChoice(game, items[0].id, "", "None").ok);
  EXPECT_FALSE(GameMods::SetEnabled(GameMods::List::Mods, game, "none", true).ok);
  items = get();
  EXPECT_EQ(items[0].state, GameMods::State::On);
  EXPECT_EQ(items[0].choices[0].options[static_cast<size_t>(items[0].choices[0].chosen)],
            "2560x1440");
  for (const GameMods::Item& item : items)
    std::cout << item.name << " | " << item.notes << "\n";
}

// Built-in codes of the shipped catalogue against the real Sys INIs, read back the way a boot does.
TEST_F(GameModsTest, BuiltinCodesOfTheShippedCatalogue)
{
  if (!File::Exists(File::GetSysDirectory() + "GameMods/mods.json"))
    GTEST_SKIP() << "the Sys folder is not where this binary looks";
  size_t checked = 0;
  for (const auto& e : Internal::LoadEntries(GameMods::List::Mods))
  {
    if (e.kind != "builtin")
      continue;
    for (const auto& game : e.game_ids)
    {
      std::vector<std::optional<u16>> revisions;
      for (const u16 r : e.revisions)
        revisions.push_back(r);
      if (revisions.empty())
        revisions.push_back(std::nullopt);
      const auto enabled = [&](const std::optional<u16>& revision) {
        const Common::IniFile global = SConfig::LoadDefaultGameIni(game, revision);
        const Common::IniFile local = SConfig::LoadLocalGameIni(game, revision);
        const std::string name = e.code_name;
        if (e.code_type == "gecko")
        {
          for (const auto& c : Gecko::LoadCodes(global, local))
          {
            if ((c.name == name || c.name.starts_with(name + " [")) && c.enabled)
              return true;
          }
        }
        else if (e.code_type == "ar")
        {
          for (const auto& c : ActionReplay::LoadCodes(global, local))
          {
            if ((c.name == name || c.name.starts_with(name + " [")) && c.enabled)
              return true;
          }
        }
        else
        {
          std::vector<PatchEngine::Patch> patches;
          PatchEngine::LoadPatchSection("OnFrame", &patches, global, local);
          for (const auto& c : patches)
          {
            if ((c.name == name || c.name.starts_with(name + " [")) && c.enabled)
              return true;
          }
        }
        return false;
      };
      const auto result = GameMods::SetEnabled(GameMods::List::Mods, game, e.id, true);
      ASSERT_TRUE(result.ok) << e.id << " " << game << ": " << result.error;
      for (const auto& revision : revisions)
        EXPECT_TRUE(enabled(revision)) << e.id << " " << game;
      ASSERT_TRUE(GameMods::SetEnabled(GameMods::List::Mods, game, e.id, false).ok);
      for (const auto& revision : revisions)
        EXPECT_FALSE(enabled(revision)) << e.id << " " << game << " off";
      ++checked;
    }
  }
  EXPECT_GT(checked, 0u);
}

namespace
{
// A ROM of 0x1000 bytes with Super Mario 64's header, and a patch that changes its CRC and the rest.
std::vector<u8> MakeN64Rom()
{
  std::vector<u8> rom(0x1000);
  for (size_t i = 0x40; i < rom.size(); ++i)
    rom[i] = static_cast<u8>(i * 7);
  const std::array<u8, 24> start{0x80, 0x37, 0x12, 0x40, 0, 0, 0, 0,    0,    0,    0,    0,
                                 0,    0,    0,    0,    0x63, 0x5A, 0x2B, 0xFF, 0x8B, 0x02, 0x23, 0x26};
  std::ranges::copy(start, rom.begin());
  const std::array<u8, 5> code{'N', 'S', 'M', 'E', 0};
  std::ranges::copy(code, rom.begin() + 0x3B);
  return rom;
}

std::vector<u8> MakeN64Patch()
{
  return {0xD6, 0xC3, 0xC4, 0,     // VCDIFF
          4,    2,    'h',  'i',   // an application header
          1,                       // a window from the source
          0xA0, 0,    0,           // 0x1000 bytes of it, from 0
          25,   0xA0, 0,    0,     // the size of the rest, 0x1000 bytes to make, not compressed
          6,    11,   3,           // the sizes of the three parts
          1,    2,    3,    4,     // to add: the new CRC's start
          0xEE, 9,                 // to run, to add
          19,   16,                // copy 16 from 0
          5,                       // add 4
          19,   0x9F, 0x5C,        // copy 0xFDC from 0x14
          0,    14,                // run 14
          2,                       // add 1
          19 + 16, 1,              // copy 1, as far back as the address says
          0,    20,   1};
}
}  // namespace

TEST(GameModsRomPatch, Xdelta)
{
  const std::vector<u8> rom = MakeN64Rom();
  const std::vector<u8> patch = MakeN64Patch();
  std::vector<u8> expected = rom;
  std::ranges::copy(std::array<u8, 4>{1, 2, 3, 4}, expected.begin() + 0x10);
  std::fill(expected.begin() + 0xFF0, expected.end() - 2, u8{0xEE});
  expected[0xFFE] = expected[0xFFF] = 9;
  const auto patched = GameMods::ApplyXdelta(rom, patch);
  ASSERT_TRUE(patched);
  EXPECT_EQ(*patched, expected);

  // Cut off anywhere, or for a file that is shorter.
  for (size_t size = 0; size < patch.size(); ++size)
    EXPECT_FALSE(GameMods::ApplyXdelta(rom, std::span(patch).first(size))) << size;
  EXPECT_FALSE(GameMods::ApplyXdelta(std::span(rom).first(0x800), patch));
  // Any byte wrong: refused or another file, never more than that.
  for (size_t at = 0; at < patch.size(); ++at)
  {
    for (const u8 value : {0x00, 0x7F, 0x80, 0xFF})
    {
      std::vector<u8> damaged = patch;
      damaged[at] = value;
      GameMods::ApplyXdelta(rom, damaged);
    }
  }
}

// BOTOVR_XDELTA_TEST: the source, the patch and what comes out, with ':' between them.
TEST(GameModsRomPatch, RealPatch)
{
  const char* const files = std::getenv("BOTOVR_XDELTA_TEST");
  if (!files)
    GTEST_SKIP() << "BOTOVR_XDELTA_TEST is not set";
  std::vector<std::vector<u8>> data;
  for (const std::string& path : SplitString(files, ':'))
  {
    std::string text;
    ASSERT_TRUE(File::ReadFileToString(path, text)) << path;
    data.emplace_back(text.begin(), text.end());
  }
  ASSERT_EQ(data.size(), 3u);
  const auto patched = GameMods::ApplyXdelta(data[0], data[1]);
  ASSERT_TRUE(patched);
  EXPECT_TRUE(*patched == data[2]);
  std::ranges::reverse(data[0]);
  EXPECT_FALSE(GameMods::ApplyXdelta(data[0], data[1]));
}

TEST_F(GameModsTest, N64ModIsPutIntoTheRom)
{
  if (!File::Exists(File::GetSysDirectory() + "GameMods/n64-mods.json"))
    GTEST_SKIP() << "the Sys folder is not where this binary looks";
  std::string text;
  ASSERT_TRUE(File::ReadFileToString(File::GetSysDirectory() + "GameMods/n64-mods.json", text));
  picojson::value root;
  ASSERT_TRUE(picojson::parse(root, text).empty());
  const auto parsed = Internal::ParseN64Catalog(text);
  ASSERT_TRUE(parsed);
  EXPECT_EQ(parsed->size(),
            root.get<picojson::object>().at("mods").get<picojson::array>().size());

  // Its codes need the version's checksums, too.
  const auto items = GameMods::GetItems(GameMods::List::Mods, "NSME", 0);
  ASSERT_EQ(items.size(), 1u);
  EXPECT_EQ(items[0].state, GameMods::State::Available);
  EXPECT_TRUE(items[0].downloads);
  EXPECT_TRUE(GameMods::GetItems(GameMods::List::Mods, "NZLE", 0).empty());
  const std::string id = items[0].id;
  const auto on = [&](bool enabled) {
    return GameMods::SetEnabled(GameMods::List::Mods, "NSME", id, enabled).ok;
  };
  const std::vector<u8> original = MakeN64Rom();
  std::vector<u8> rom = original;
  EXPECT_FALSE(on(true));  // not downloaded
  EXPECT_TRUE(GameMods::ApplyRomPatch("NSME", &rom).name.empty());

  const auto found = std::ranges::find(*parsed, id, &Internal::Entry::id);
  ASSERT_NE(found, parsed->end());
  const Internal::Entry& entry = *found;
  const std::string unpacked = m_dir + "/unpacked";
  const std::string file = unpacked + "/" + entry.file;
  File::CreateFullPath(file);
  const std::vector<u8> patch = MakeN64Patch();
  ASSERT_TRUE(File::WriteStringToFile(file, std::string(patch.begin(), patch.end())));
  File::CreateFullPath(Internal::ModDir(entry));
  ASSERT_EQ(Internal::FinishRomPatch(unpacked, entry), "");
  EXPECT_EQ(GameMods::GetItems(GameMods::List::Mods, "NSME", 0)[0].state, GameMods::State::Off);
  ASSERT_TRUE(on(true));
  EXPECT_EQ(GameMods::GetItems(GameMods::List::Mods, "NSME", 0)[0].state, GameMods::State::On);

  // The same from a dump in each byte order.
  const auto patched = GameMods::ApplyXdelta(original, patch);
  ASSERT_TRUE(patched);
  for (const size_t unit : {1, 2, 4})
  {
    rom = original;
    for (size_t at = 0; at < rom.size(); at += unit)
      std::reverse(rom.begin() + at, rom.begin() + at + unit);
    const GameMods::RomPatchResult result = GameMods::ApplyRomPatch("NSME", &rom);
    EXPECT_EQ(result.name, entry.name);
    EXPECT_EQ(result.error, "");
    EXPECT_EQ(rom, *patched);
    EXPECT_EQ(GameMods::GetRomPatchInUse(), id);
  }
  // Another ROM of the game stays as it is.
  const GameMods::RomPatchResult again = GameMods::ApplyRomPatch("NSME", &rom);
  EXPECT_EQ(again.name, "");
  EXPECT_NE(again.error, "");
  EXPECT_EQ(rom, *patched);

  ASSERT_TRUE(on(false));
  rom = original;
  const GameMods::RomPatchResult off = GameMods::ApplyRomPatch("NSME", &rom);
  EXPECT_EQ(off.name + off.error, "");
  EXPECT_EQ(rom, original);
  EXPECT_EQ(GameMods::GetRomPatchInUse(), "");
  // A game that is switched to Flat or VR goes on with what it ran with.
  EXPECT_EQ(GameMods::ApplyRomPatch("NSME", &rom, id).name, entry.name);
  EXPECT_EQ(rom, *patched);
  ASSERT_TRUE(on(true));
  rom = original;
  EXPECT_EQ(GameMods::ApplyRomPatch("NSME", &rom, "").name, "");
  EXPECT_EQ(rom, original);
  // The codes are for the game without it.
  EXPECT_EQ(GameMods::GetItems(GameMods::List::Mods, "NSME-635A2BFF8B022326", 0).size(), 1u);
  EXPECT_TRUE(GameMods::Remove(GameMods::List::Mods, "NSME-635A2BFF8B022326", id).ok);
  EXPECT_GT(GameMods::GetItems(GameMods::List::Mods, "NSME-635A2BFF8B022326", 0).size(), 1u);
  EXPECT_EQ(GameMods::GetItems(GameMods::List::Mods, "NSME", 0)[0].state,
            GameMods::State::Available);
}
