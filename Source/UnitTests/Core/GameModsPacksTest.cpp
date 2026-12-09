// Copyright 2026 simplysanatori
// SPDX-License-Identifier: GPL-3.0-or-later

// Packs, editions, Add from File and Retro Rewind's feed (Core/GameMods/Packs.*), after KartFrame's
// mods_tool_tests (github.com/simplysanatori/KartFrame, runtime/tests/mods_tool_tests.cpp).

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "Common/CommonPaths.h"
#include "Common/FileUtil.h"
#include "Core/GameMods/GameMods.h"
#include "Core/GameMods/GameModsInternal.h"
#include "Core/GameMods/Packs.h"

namespace fs = std::filesystem;
namespace Internal = GameMods::Internal;
using GameMods::List;
using GameMods::State;

namespace
{
constexpr const char* GAME = "RMCP01";

std::string Riiv(const std::string& id, const std::string& extra = "", std::string xml = "")
{
  if (xml.empty())
    xml = id;
  return R"({"id":")" + id + R"(","name":"Name )" + id + R"(","title":"Game","game_ids":[")" + GAME +
         R"(","RMCE01"],"author":"Someone","licence":"Not stated","homepage":"https://example.com/x",)"
         R"("notes":"A note.","kind":"riivolution","category":"mod","xml":"riivolution/)" + xml +
         R"(.xml","source":{"type":"https","url":"https://example.com/)" + id + R"(.zip"},"size":1000)" +
         extra + "}";
}

std::string Catalog(const std::vector<std::string>& mods, const std::string& packs = "")
{
  std::string list;
  for (const auto& m : mods)
    list += (list.empty() ? "" : ",") + m;
  std::string text = R"({"schema":1,"mods":[)" + list + "]";
  if (!packs.empty())
    text += R"(,"native":{"kartframe":{"schema":1,"packs":[]},"botovr":{"schema":1,"packs":[)" + packs + "]}}";
  return text + "}";
}

const std::string DELUXE =
    R"({"id":"dx","name":"Deluxe X","link":"https://discord.gg/example","link_label":"Get It",)"
    R"("editions":[{"id":"purple","name":"Purple","tooltip":"Music","entry":"a"},)"
    R"({"id":"lite","name":"Purple Lite","entry":"b"},)"
    R"({"id":"blue","name":"Blue","format":"disc","size":4000}]})";
const std::string FEED_PACK =
    R"({"id":"rr","name":"Retro Rewind","install":{"type":"retro_rewind_feed"},)"
    R"("editions":[{"id":"default","name":"Retro Rewind","entry":"rr-entry"}]})";

// A zip with stored files (as GameModsTest's).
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

std::string Read(const std::string& path)
{
  std::string text;
  File::ReadFileToString(path, text);
  return text;
}

void Write(const std::string& path, const std::string& text)
{
  File::CreateFullPath(path);
  ASSERT_TRUE(File::WriteStringToFile(path, text));
}

// Waits for the worker; the phase it ended in.
GameMods::Progress::Phase WaitForWorker(int seconds = 30)
{
  using Phase = GameMods::Progress::Phase;
  for (int i = 0; i < seconds * 20; ++i)
  {
    const Phase phase = GameMods::GetProgress().phase;
    if (phase != Phase::Downloading && phase != Phase::Unpacking)
      return phase;
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  return GameMods::GetProgress().phase;
}

class GameModsPacksTest : public ::testing::Test
{
protected:
  void SetUp() override
  {
    m_old_user = File::GetUserPath(D_USER_IDX);
    m_dir = File::CreateTempDir();
    ASSERT_FALSE(m_dir.empty());
    File::SetUserPath(D_USER_IDX, m_dir + DIR_SEP);
    Internal::ResetCatalogCache();
    Internal::SetFeedLatest("");
    Internal::SetRunningGameForTest("");  // no game running
  }

  void TearDown() override
  {
    GameMods::Shutdown();
    Internal::ResetCatalogCache();
    Internal::SetFeedLatest("");
    Internal::SetRunningGameForTest(std::nullopt);
    File::SetUserPath(D_USER_IDX, m_old_user);
    File::DeleteDirRecursively(m_dir);
  }

  void SetCatalog(const std::string& json)
  {
    const std::string path = Internal::CatalogCachePath(List::Mods);
    Write(path, json);
    Internal::ResetCatalogCache();
  }

  static std::vector<GameMods::Item> Items() { return GameMods::GetItems(List::Mods, GAME, 0); }

  static GameMods::Item ItemOf(const std::string& id)
  {
    for (auto& item : Items())
    {
      if (item.id == id)
        return item;
    }
    ADD_FAILURE() << "no item " << id;
    return {};
  }

  // An installed edition, as the worker leaves it.
  static void Install(const std::string& entry, const std::string& xml_body = "<wiidisc/>")
  {
    Write(Internal::RiivolutionDir(entry) + "/riivolution/" + entry + ".xml", xml_body);
  }

  std::string m_old_user;
  std::string m_dir;
};
}  // namespace

TEST(GameModsPacks, VersionOrder)
{
  using Internal::VersionKey;
  EXPECT_LT(VersionKey("6.13.5"), VersionKey("6.13.10"));
  EXPECT_LT(VersionKey("6.2"), VersionKey("6.2.1"));
  EXPECT_FALSE(VersionKey("7") < VersionKey("6.9"));
  EXPECT_EQ(VersionKey("3.10.0"), (std::vector<long>{3, 10, 0}));
  EXPECT_TRUE(Internal::IsVersion("6.13.5"));
  EXPECT_FALSE(Internal::IsVersion("6"));
  EXPECT_FALSE(Internal::IsVersion("6..1"));
  EXPECT_FALSE(Internal::IsVersion("6.1a"));
  EXPECT_FALSE(Internal::IsVersion(".6.1"));
}

TEST(GameModsPacks, FeedParse)
{
  // Lines as the server has them, out of order, with an old address and junk.
  const auto feed = Internal::ParseRrFeed(
      "http://update.rwfc.net:8000/RetroRewind/zip/6.13.5-full.zip\n",
      "6.13.5 https://cdn.update.rwfc.net/RetroRewind/zip/6.13.5.zip /6.13.5.zip Assets\r\n"
      "6.13.10 http://update.rwfc.net:8000/RetroRewind/zip/6.13.10.zip /6.13.10.zip Assets\n"
      "not-a-version https://x/y.zip /y.zip Assets\n"
      "6.13.4 https://cdn.update.rwfc.net/RetroRewind/zip/6.13.4.zip /6.13.4.zip Assets\n"
      "6.13.6 too-few-fields\n",
      "6.13.5 /RetroRewind6/Tracks/120.szs\n6.13.5 /6.13.5.zip\nbad line\n");
  ASSERT_TRUE(feed);
  EXPECT_EQ(feed->install, "https://update.rwfc.net/RetroRewind/zip/6.13.5-full.zip");
  ASSERT_EQ(feed->versions.size(), 3u);
  EXPECT_EQ(feed->versions[0].first, "6.13.4");
  EXPECT_EQ(feed->versions[1].first, "6.13.5");
  EXPECT_EQ(feed->versions[2].first, "6.13.10");
  EXPECT_EQ(feed->versions[2].second, "https://update.rwfc.net/RetroRewind/zip/6.13.10.zip");
  EXPECT_EQ(feed->Latest(), "6.13.10");
  EXPECT_EQ(feed->deletions.size(), 2u);
  EXPECT_FALSE(Internal::ParseRrFeed("", "6.1 a b c", ""));
  EXPECT_EQ(Internal::RrLatest("1.2 u n f\n1.10 u n f\n1.9 u n f\n"), "1.10");
  EXPECT_EQ(Internal::RrLatest(""), "");
}

TEST(GameModsPacks, FeedPlan)
{
  Internal::RrFeed feed;
  feed.install = "https://x/full.zip";
  feed.versions = {{"6.13.3", "u3"}, {"6.13.4", "u4"}, {"6.13.5", "u5"}};
  feed.deletions = {{"6.13.3", "/RetroRewind6/old3.szs"},
                    {"6.13.4", "/RetroRewind6/Tracks/120.szs"},
                    {"6.13.4", "/6.13.4.zip"},                // the update zip itself: not ours
                    {"6.13.5", "/RetroRewind6/../escape"},   // unsafe
                    {"6.13.5", "/riivolution/RetroRewind6.xml"},  // outside RetroRewind6
                    {"6.13.5", "/RetroRewind6/Assets/"}};
  const auto steps = Internal::PlanRrUpdate(feed, "6.13.3");
  ASSERT_EQ(steps.size(), 2u);
  EXPECT_EQ(steps[0], (Internal::RrStep{"6.13.4", "u4", {"RetroRewind6/Tracks/120.szs"}}));
  EXPECT_EQ(steps[1], (Internal::RrStep{"6.13.5", "u5", {"RetroRewind6/Assets"}}));
  EXPECT_TRUE(Internal::PlanRrUpdate(feed, "6.13.5").empty());
  EXPECT_EQ(Internal::PlanRrUpdate(feed, "6.13.10").size(), 0u);
  EXPECT_EQ(Internal::PlanRrUpdate(feed, "6.0").size(), 3u);
}

TEST(GameModsPacks, CatalogueOldAndNew)
{
  // The entries read the same with the block or without it.
  const std::string with = Catalog({Riiv("a"), Riiv("b")}, DELUXE);
  const std::string without = Catalog({Riiv("a"), Riiv("b")});
  ASSERT_TRUE(Internal::ParseCatalog(List::Mods, with));
  EXPECT_EQ(Internal::ParseCatalog(List::Mods, with)->size(), 2u);
  EXPECT_EQ(Internal::ParseCatalog(List::Mods, without)->size(), 2u);
  EXPECT_TRUE(Internal::ParsePacks(without).empty());

  const auto packs = Internal::ParsePacks(with);
  ASSERT_EQ(packs.size(), 1u);
  EXPECT_EQ(packs[0].id, "dx");
  EXPECT_EQ(packs[0].link, "https://discord.gg/example");
  EXPECT_EQ(packs[0].link_label, "Get It");
  ASSERT_EQ(packs[0].editions.size(), 3u);
  EXPECT_EQ(packs[0].editions[0].tooltip, "Music");
  EXPECT_TRUE(packs[0].editions[2].disc);
  EXPECT_EQ(packs[0].editions[2].size, 4000u);
  EXPECT_FALSE(packs[0].feed);

  // Bad packs are dropped, good ones stay; a bad edition is left out of its pack.
  const auto mixed = Internal::ParsePacks(Catalog(
      {}, R"({"id":"BAD","name":"x","editions":[{"id":"e","name":"E","entry":"a"}]},)"
          R"({"id":"extra","name":"x","more":1,"editions":[{"id":"e","name":"E","entry":"a"}]},)"
          R"({"id":"http","name":"x","link":"http://x","editions":[{"id":"e","name":"E","entry":"a"}]},)"
          R"({"id":"feed2","name":"x","install":{"type":"retro_rewind_feed"},"editions":[)"
          R"({"id":"e","name":"E","entry":"a"},{"id":"f","name":"F","entry":"b"}]},)"
          R"({"id":"ok","name":"x","editions":[{"id":"e","name":"E","entry":"a"},)"
          R"({"id":"both","name":"B","entry":"b","format":"disc"},{"id":"e","name":"Twice","entry":"b"}]})"));
  ASSERT_EQ(mixed.size(), 1u);
  EXPECT_EQ(mixed[0].id, "ok");
  EXPECT_EQ(mixed[0].editions.size(), 1u);

  // The bundled packs stay when the fetched list has none; a fetched pack replaces its id.
  const auto entries = *Internal::ParseCatalog(List::Mods, with);
  Internal::Pack newer = packs[0];
  newer.name = "Newer";
  EXPECT_EQ(Internal::MergePacks(packs, {}, entries), packs);
  EXPECT_EQ(Internal::MergePacks(packs, {newer}, entries)[0].name, "Newer");
  // An edition whose entry is gone goes; a pack left with only disc images goes.
  const auto only_a = *Internal::ParseCatalog(List::Mods, Catalog({Riiv("a")}));
  ASSERT_EQ(Internal::MergePacks(packs, {}, only_a).size(), 1u);
  EXPECT_EQ(Internal::MergePacks(packs, {}, only_a)[0].editions.size(), 2u);
  EXPECT_TRUE(Internal::MergePacks(packs, {}, {}).empty());
}

TEST_F(GameModsPacksTest, PackReplacesItsEntries)
{
  SetCatalog(Catalog({Riiv("a"), Riiv("b"), Riiv("other")}, DELUXE));
  const auto items = Items();
  std::vector<std::string> ids;
  for (const auto& item : items)
    ids.push_back(item.id);
  EXPECT_EQ(std::ranges::count(ids, "dx"), 1);
  EXPECT_EQ(std::ranges::count(ids, "a"), 0);
  EXPECT_EQ(std::ranges::count(ids, "b"), 0);
  EXPECT_EQ(std::ranges::count(ids, "other"), 1);

  const GameMods::Item dx = ItemOf("dx");
  EXPECT_EQ(dx.name, "Deluxe X");
  ASSERT_EQ(dx.editions.size(), 3u);
  EXPECT_EQ(dx.edition, 0);
  EXPECT_EQ(dx.state, State::Available);
  EXPECT_TRUE(dx.downloads);
  EXPECT_TRUE(dx.add_file);
  EXPECT_EQ(dx.size, 1000u);
  EXPECT_EQ(dx.link_label, "Get It");
  EXPECT_TRUE(dx.editions[0].downloads);
  EXPECT_FALSE(dx.editions[2].downloads);
  EXPECT_TRUE(dx.editions[2].disc);
  // Not for a disc no edition lists.
  for (const auto& item : GameMods::GetItems(List::Mods, "RMCK01", 0))
    EXPECT_NE(item.id, "dx");
  // Older lists without the block: the entries as before.
  SetCatalog(Catalog({Riiv("a"), Riiv("b")}));
  EXPECT_EQ(Items().size(), 2u);
}

TEST_F(GameModsPacksTest, EditionChoiceIsSavedAndOnIsExclusive)
{
  SetCatalog(Catalog({Riiv("a"), Riiv("b")}, DELUXE));
  EXPECT_FALSE(GameMods::SetEdition(GAME, "dx", "gold").ok);
  ASSERT_TRUE(GameMods::SetEdition(GAME, "dx", "lite").ok);
  EXPECT_EQ(ItemOf("dx").edition, 1);
  EXPECT_EQ(Internal::LoadPackRecord("dx").edition, "lite");

  // Not installed: nothing to switch on.
  EXPECT_FALSE(GameMods::SetEnabled(List::Mods, GAME, "dx", true).ok);
  Install("b");
  EXPECT_EQ(ItemOf("dx").state, State::Off);
  ASSERT_TRUE(GameMods::SetEnabled(List::Mods, GAME, "dx", true).ok);
  EXPECT_EQ(ItemOf("dx").state, State::On);
  EXPECT_EQ(GameMods::GetEnabledRiivolutionXmls(GAME).size(), 1u);

  // The other edition on: the first goes off.
  Install("a");
  ASSERT_TRUE(GameMods::SetEdition(GAME, "dx", "purple").ok);
  EXPECT_EQ(ItemOf("dx").state, State::Off);
  ASSERT_TRUE(GameMods::SetEnabled(List::Mods, GAME, "dx", true).ok);
  EXPECT_EQ(GameMods::GetEnabledRiivolutionXmls(GAME),
            std::vector<std::string>{Internal::RiivolutionDir("a") + "/riivolution/a.xml"});
  // Per game: the other region's disc is untouched.
  EXPECT_TRUE(GameMods::GetEnabledRiivolutionXmls("RMCE01").empty());

  // A disc image is not a pack: nothing to install or switch.
  ASSERT_TRUE(GameMods::SetEdition(GAME, "dx", "blue").ok);
  const GameMods::Item blue = ItemOf("dx");
  EXPECT_EQ(blue.edition, 2);
  EXPECT_FALSE(blue.add_file);
  EXPECT_FALSE(blue.downloads);
  EXPECT_FALSE(GameMods::StartInstall(List::Mods, GAME, "dx"));

  // Off switches every edition off; Remove takes the chosen one's files.
  ASSERT_TRUE(GameMods::SetEdition(GAME, "dx", "purple").ok);
  ASSERT_TRUE(GameMods::SetEnabled(List::Mods, GAME, "dx", false).ok);
  EXPECT_TRUE(GameMods::GetEnabledRiivolutionXmls(GAME).empty());
  ASSERT_TRUE(GameMods::Remove(List::Mods, GAME, "dx").ok);
  EXPECT_FALSE(File::Exists(Internal::RiivolutionDir("a")));
  EXPECT_TRUE(File::Exists(Internal::RiivolutionDir("b")));
  EXPECT_EQ(ItemOf("dx").state, State::Available);
}

TEST_F(GameModsPacksTest, CatalogueUpdate)
{
  SetCatalog(Catalog({Riiv("a", R"(,"updated":"2026-03-01")"), Riiv("b")}, DELUXE));
  Install("a");
  // Installed by an older build: no record, no Update.
  EXPECT_FALSE(ItemOf("dx").update);

  Internal::PackRecord record;
  record.installed["purple"] = {"2026-02-08", false};
  ASSERT_TRUE(Internal::SavePackRecord("dx", record));
  GameMods::Item item = ItemOf("dx");
  EXPECT_TRUE(item.update);
  EXPECT_EQ(item.installed_version, "2026-02-08");
  EXPECT_EQ(item.update_version, "2026-03-01");

  // From the player's own file: never.
  record.installed["purple"] = {"", true};
  ASSERT_TRUE(Internal::SavePackRecord("dx", record));
  EXPECT_FALSE(ItemOf("dx").update);
  EXPECT_EQ(Internal::LoadPackRecord("dx"), record);

  record.installed["purple"] = {"2026-03-01", false};
  ASSERT_TRUE(Internal::SavePackRecord("dx", record));
  EXPECT_FALSE(ItemOf("dx").update);
}

TEST_F(GameModsPacksTest, FeedUpdateState)
{
  SetCatalog(Catalog({Riiv("rr-entry")}, FEED_PACK));
  GameMods::Item item = ItemOf("rr");
  EXPECT_EQ(item.state, State::Available);
  EXPECT_TRUE(item.downloads);  // from the feed, whatever the entry's source
  EXPECT_FALSE(item.update);

  Install("rr-entry");
  Write(Internal::RiivolutionDir("rr-entry") + "/RetroRewind6/version.txt", "6.13.3\n");
  item = ItemOf("rr");
  EXPECT_EQ(item.installed_version, "6.13.3");
  EXPECT_FALSE(item.update);  // no check yet

  Internal::SetFeedLatest("6.13.5");
  item = ItemOf("rr");
  EXPECT_TRUE(item.update);
  EXPECT_EQ(item.update_version, "6.13.5");
  Internal::SetFeedLatest("6.13.3");
  EXPECT_FALSE(ItemOf("rr").update);
}

TEST_F(GameModsPacksTest, ApplyUpdateWithDeletions)
{
  const std::string dir = Internal::RiivolutionDir("rr-entry");
  Write(dir + "/riivolution/RetroRewind6.xml", "old xml");
  Write(dir + "/RetroRewind6/xml/RetroRewind6.xml", "old xml");
  Write(dir + "/RetroRewind6/version.txt", "6.13.3\n");
  Write(dir + "/RetroRewind6/Tracks/120.szs", "gone");
  Write(dir + "/RetroRewind6/Tracks/121.szs", "kept");
  Write(dir + "/RetroRewind6/Binaries/Code.pul", "old code");
  Write(dir + "/RetroRewind6/Old/a.szs", "gone too");

  const std::string unpacked = m_dir + "/update";
  Write(unpacked + "/RetroRewind6/Binaries/Code.pul", "new code");
  Write(unpacked + "/RetroRewind6/xml/RetroRewind6.xml", "new xml");
  Write(unpacked + "/RetroRewind6/version.txt", "6.13.4\n");
  Write(unpacked + "/elsewhere.txt", "not ours");

  const Internal::RrStep step{"6.13.4", "u", {"RetroRewind6/Tracks/120.szs", "RetroRewind6/Old"}};
  ASSERT_EQ(Internal::ApplyRrStep(dir, unpacked, step), "");
  EXPECT_EQ(Read(dir + "/RetroRewind6/Binaries/Code.pul"), "new code");
  EXPECT_EQ(Read(dir + "/RetroRewind6/Tracks/121.szs"), "kept");
  EXPECT_FALSE(File::Exists(dir + "/RetroRewind6/Tracks/120.szs"));
  EXPECT_FALSE(File::Exists(dir + "/RetroRewind6/Old"));
  EXPECT_FALSE(File::Exists(dir + "/elsewhere.txt"));
  EXPECT_EQ(Read(dir + "/riivolution/RetroRewind6.xml"), "new xml");
  EXPECT_EQ(Internal::ReadRrVersion(dir), "6.13.4");
}

TEST_F(GameModsPacksTest, AddFromFile)
{
  SetCatalog(Catalog({Riiv("a"), Riiv("b")}, DELUXE));
  ASSERT_TRUE(GameMods::SetEdition(GAME, "dx", "lite").ok);
  EXPECT_TRUE(GameMods::IsPackFileName("Deluxe.ZIP"));
  EXPECT_FALSE(GameMods::IsPackFileName("Deluxe.txt"));

  const std::string file = m_dir + "/Downloads/MKW Deluxe Lite.zip";
  Write(m_dir + "/Downloads/notes.txt", "x");
  EXPECT_FALSE(GameMods::StartAddFromFile(GAME, "dx", m_dir + "/Downloads/notes.txt"));
  EXPECT_FALSE(GameMods::StartAddFromFile(GAME, "dx", m_dir + "/Downloads/missing.zip"));
  // A wrapper folder, as zips made on a computer often have.
  Write(file, MakeZip({{"Deluxe/", ""},
                       {"Deluxe/riivolution/", ""},
                       {"Deluxe/riivolution/b.xml", "<wiidisc/>"},
                       {"Deluxe/mkwdx/Code.pul", "code"}}));
  ASSERT_TRUE(GameMods::StartAddFromFile(GAME, "dx", file));
  ASSERT_EQ(WaitForWorker(), GameMods::Progress::Phase::Done) << GameMods::GetProgress().error;
  EXPECT_EQ(GameMods::GetProgress().id, "dx");
  EXPECT_EQ(GameMods::GetProgress().Percent(), 100);

  EXPECT_TRUE(File::Exists(file));  // the player's file stays
  EXPECT_EQ(Read(Internal::RiivolutionDir("b") + "/mkwdx/Code.pul"), "code");
  const GameMods::Item item = ItemOf("dx");
  EXPECT_EQ(item.state, State::On);
  EXPECT_FALSE(item.update);
  EXPECT_TRUE(Internal::LoadPackRecord("dx").installed.at("lite").file);

  // A zip without the pack's XML: refused, nothing changes.
  const std::string wrong = m_dir + "/Downloads/wrong.zip";
  Write(wrong, MakeZip({{"other/readme.txt", "x"}}));
  ASSERT_TRUE(GameMods::SetEdition(GAME, "dx", "purple").ok);
  ASSERT_TRUE(GameMods::StartAddFromFile(GAME, "dx", wrong));
  EXPECT_EQ(WaitForWorker(), GameMods::Progress::Phase::Failed);
  EXPECT_FALSE(GameMods::GetProgress().error.empty());
  EXPECT_FALSE(File::Exists(Internal::RiivolutionDir("a")));
  EXPECT_EQ(GameMods::GetEnabledRiivolutionXmls(GAME).size(), 1u);

  // A newer zip over the installed edition: its files replace the old ones, and it stays on.
  ASSERT_TRUE(GameMods::SetEdition(GAME, "dx", "lite").ok);
  const std::string newer = m_dir + "/Downloads/newer.zip";
  Write(newer, MakeZip({{"riivolution/b.xml", "<wiidisc version=\"2\"/>"},
                        {"mkwdx/New.pul", "new"}}));
  ASSERT_TRUE(GameMods::StartAddFromFile(GAME, "dx", newer));
  ASSERT_EQ(WaitForWorker(), GameMods::Progress::Phase::Done) << GameMods::GetProgress().error;
  EXPECT_FALSE(File::Exists(Internal::RiivolutionDir("b") + "/mkwdx/Code.pul"));
  EXPECT_EQ(Read(Internal::RiivolutionDir("b") + "/mkwdx/New.pul"), "new");
  EXPECT_EQ(Read(Internal::RiivolutionDir("b") + "/riivolution/b.xml"), "<wiidisc version=\"2\"/>");
  EXPECT_EQ(ItemOf("dx").state, State::On);
}

// Mario Kart Wii running: its packs' files are not replaced or removed under it.
TEST_F(GameModsPacksTest, NothingChangesUnderTheRunningGame)
{
  SetCatalog(Catalog({Riiv("a", R"(,"updated":"2026-03-01")"), Riiv("b")}, DELUXE));
  Install("a", "<wiidisc/>");
  Write(Internal::RiivolutionDir("a") + "/old.szs", "old");
  Internal::PackRecord record;
  record.installed["purple"] = {"2026-02-08", false};
  ASSERT_TRUE(Internal::SavePackRecord("dx", record));
  ASSERT_TRUE(GameMods::SetEnabled(List::Mods, GAME, "dx", true).ok);

  for (const char* running : {"RMCP01", "RMCE01"})
  {
    Internal::SetRunningGameForTest(running);
    const GameMods::Item item = ItemOf("dx");
    EXPECT_TRUE(item.in_use);
    EXPECT_TRUE(item.update);  // still said; the check is allowed
    EXPECT_TRUE(GameMods::IsPackInUse("dx"));
    // Update, Remove and Add from File over the installed edition are refused.
    EXPECT_FALSE(GameMods::StartInstall(List::Mods, GAME, "dx"));
    const GameMods::Result removed = GameMods::Remove(List::Mods, GAME, "dx");
    EXPECT_FALSE(removed.ok);
    EXPECT_EQ(removed.error, GameMods::PACK_IN_USE);
    const std::string zip = m_dir + "/purple.zip";
    Write(zip, MakeZip({{"riivolution/a.xml", "<wiidisc/>"}}));
    EXPECT_FALSE(GameMods::StartAddFromFile(GAME, "dx", zip));
    EXPECT_EQ(GameMods::GetProgress().phase, GameMods::Progress::Phase::Idle);
    EXPECT_EQ(Read(Internal::RiivolutionDir("a") + "/old.szs"), "old");
    EXPECT_EQ(ItemOf("dx").state, State::On);
  }

  // An edition that is not installed can still be added: nothing of it is in use.
  Internal::SetRunningGameForTest("RMCP01");
  ASSERT_TRUE(GameMods::SetEdition(GAME, "dx", "lite").ok);
  const std::string lite = m_dir + "/lite.zip";
  Write(lite, MakeZip({{"riivolution/b.xml", "<wiidisc/>"}}));
  ASSERT_TRUE(GameMods::StartAddFromFile(GAME, "dx", lite));
  ASSERT_EQ(WaitForWorker(), GameMods::Progress::Phase::Done) << GameMods::GetProgress().error;

  // Another game: all of it again.
  Internal::SetRunningGameForTest("GALE01");
  EXPECT_FALSE(ItemOf("dx").in_use);
  EXPECT_FALSE(GameMods::IsPackInUse("dx"));
  ASSERT_TRUE(GameMods::SetEdition(GAME, "dx", "purple").ok);
  EXPECT_TRUE(GameMods::Remove(List::Mods, GAME, "dx").ok);
  EXPECT_FALSE(File::Exists(Internal::RiivolutionDir("a")));
}

TEST(GameModsPacks, ProgressPercent)
{
  GameMods::Progress p;
  EXPECT_EQ(p.Percent(), 0);
  p.bytes_total = 200;
  p.bytes_done = 50;
  EXPECT_EQ(p.Percent(), 25);
  p.percent = 70;
  EXPECT_EQ(p.Percent(), 70);
  p.percent = 140;
  EXPECT_EQ(p.Percent(), 100);
}

// Against a local web server in a test build: BOTOVR_MODS_E2E_DIR is the folder it serves and
// BOTOVR_MODS_TEST_URL its address, "http://127.0.0.1:<port>/" (python3 -m http.server does).
TEST_F(GameModsPacksTest, FeedEndToEnd)
{
  const char* served = std::getenv("BOTOVR_MODS_E2E_DIR");
  if (!served || !std::getenv("BOTOVR_MODS_TEST_URL"))
    GTEST_SKIP() << "BOTOVR_MODS_E2E_DIR and BOTOVR_MODS_TEST_URL are not set";
  const std::string base = std::getenv("BOTOVR_MODS_TEST_URL");
  const std::string feed = std::string(served) + "/RetroRewind/";
  Write(feed + "RetroRewindInstall.txt", base + "RetroRewind/zip/1.0.0-full.zip\n");
  Write(feed + "RetroRewindVersion.txt",
        "1.0.0 " + base + "RetroRewind/zip/1.0.0.zip /1.0.0.zip Assets\n" +
        "1.0.1 " + base + "RetroRewind/zip/1.0.1.zip /1.0.1.zip Assets\n");
  Write(feed + "RetroRewindDelete.txt",
        "1.0.0 /RetroRewind6/never.szs\n1.0.1 /RetroRewind6/Tracks/old.szs\n1.0.1 /1.0.1.zip\n");
  Write(feed + "zip/1.0.0-full.zip",
        MakeZip({{"riivolution/RetroRewind6.xml", "<wiidisc version=\"1\"/>"},
                 {"RetroRewind6/xml/RetroRewind6.xml", "<wiidisc version=\"1\"/>"},
                 {"RetroRewind6/version.txt", "1.0.0\n"},
                 {"RetroRewind6/never.szs", "kept: 1.0.0's deletion is older than the zip"},
                 {"RetroRewind6/Tracks/old.szs", "old"},
                 {"apps/RetroRewind/boot.dol", "app"}}));
  Write(feed + "zip/1.0.1.zip", MakeZip({{"RetroRewind6/Tracks/new.szs", "new"},
                                         {"RetroRewind6/version.txt", "1.0.1\n"}}));

  SetCatalog(Catalog({Riiv("rr-entry", "", "RetroRewind6")}, FEED_PACK));
  // A full install, then the newer update with its deletions.
  ASSERT_TRUE(GameMods::StartInstall(List::Mods, GAME, "rr"));
  ASSERT_EQ(WaitForWorker(), GameMods::Progress::Phase::Done) << GameMods::GetProgress().error;
  const std::string dir = Internal::RiivolutionDir("rr-entry");
  EXPECT_EQ(Internal::ReadRrVersion(dir), "1.0.1");
  EXPECT_EQ(Read(dir + "/RetroRewind6/Tracks/new.szs"), "new");
  EXPECT_FALSE(File::Exists(dir + "/RetroRewind6/Tracks/old.szs"));
  EXPECT_TRUE(File::Exists(dir + "/RetroRewind6/never.szs"));
  GameMods::Item item = ItemOf("rr");
  EXPECT_EQ(item.state, State::On);
  EXPECT_FALSE(item.update);
  EXPECT_FALSE(GameMods::StartInstall(List::Mods, GAME, "rr"));  // nothing newer

  // A newer version on the server: the check finds it, the update applies only it.
  ASSERT_TRUE(GameMods::SetEnabled(List::Mods, GAME, "rr", false).ok);
  Write(feed + "RetroRewindVersion.txt",
        Read(feed + "RetroRewindVersion.txt") + "1.0.2 " + base +
            "RetroRewind/zip/1.0.2.zip /1.0.2.zip Assets\n");
  Write(feed + "RetroRewindDelete.txt",
        Read(feed + "RetroRewindDelete.txt") + "1.0.2 /RetroRewind6/Tracks/new.szs\n");
  Write(feed + "zip/1.0.2.zip", MakeZip({{"RetroRewind6/Tracks/newer.szs", "newer"},
                                         {"RetroRewind6/xml/RetroRewind6.xml", "<wiidisc version=\"2\"/>"},
                                         {"RetroRewind6/version.txt", "1.0.2\n"}}));
  // The full zip must not be fetched again.
  File::Delete(feed + "zip/1.0.0-full.zip");
  const u32 serial = GameMods::GetSerial();
  GameMods::CheckUpdatesAsync();
  for (int i = 0; i < 200 && GameMods::GetSerial() == serial; ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  item = ItemOf("rr");
  ASSERT_TRUE(item.update);
  EXPECT_EQ(item.update_version, "1.0.2");
  ASSERT_TRUE(GameMods::StartInstall(List::Mods, GAME, "rr"));
  ASSERT_EQ(WaitForWorker(), GameMods::Progress::Phase::Done) << GameMods::GetProgress().error;
  EXPECT_EQ(Internal::ReadRrVersion(dir), "1.0.2");
  EXPECT_EQ(Read(dir + "/RetroRewind6/Tracks/newer.szs"), "newer");
  EXPECT_FALSE(File::Exists(dir + "/RetroRewind6/Tracks/new.szs"));
  EXPECT_EQ(Read(dir + "/riivolution/RetroRewind6.xml"), "<wiidisc version=\"2\"/>");
  item = ItemOf("rr");
  EXPECT_FALSE(item.update);
  EXPECT_EQ(item.state, State::Off);  // an update keeps Off
}

TEST(GameModsPacks, ShippedCataloguePacks)
{
  const std::string path = File::GetSysDirectory() + "GameMods/mods.json";
  if (!File::Exists(path))
    GTEST_SKIP() << "the Sys folder is not where this binary looks";
  const std::string text = Read(path);
  const auto entries = Internal::ParseCatalog(List::Mods, text);
  ASSERT_TRUE(entries);
  const auto packs = Internal::MergePacks(Internal::ParsePacks(text), {}, *entries);
  ASSERT_EQ(packs.size(), 2u);
  EXPECT_EQ(packs[0].id, "retro-rewind");
  EXPECT_TRUE(packs[0].feed);
  ASSERT_EQ(packs[1].id, "deluxe-x");
  // Purple and Purple Lite from the catalogue; Blue, Red and Green are disc images.
  ASSERT_EQ(packs[1].editions.size(), 5u);
  EXPECT_EQ(packs[1].editions[0].entry, "mkw-deluxe-x");
  EXPECT_EQ(packs[1].editions[1].entry, "mkw-deluxe-x-lite");
  for (size_t i = 2; i < 5; ++i)
    EXPECT_TRUE(packs[1].editions[i].disc);
  EXPECT_TRUE(packs[1].link.starts_with("https://"));
}
