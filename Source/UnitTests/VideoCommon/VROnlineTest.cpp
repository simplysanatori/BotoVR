// Copyright 2026 Boto VR contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <chrono>
#include <set>
#include <string>
#include <thread>

#include <cstdlib>
#include <fmt/format.h>
#include <gtest/gtest.h>

#include "Common/Image.h"
#include "VideoCommon/VR/FrameUI/md3.h"

#include "Common/FileUtil.h"
#include "Common/Config/Config.h"
#include "Core/AchievementManager.h"
#include "Core/Config/AchievementSettings.h"
#include "Core/ConfigLoaders/BaseConfigLoader.h"
#include "UICommon/OnlineHttp.h"
#include "UICommon/UICommon.h"
#include "VideoCommon/VR/FrameUI/Online.h"
#include "VideoCommon/VR/FrameUI/VrMenu.h"

using namespace VR::UI;

TEST(VROnline, AllOfAsciiCanBeTyped)
{
  std::set<char> keys;
  for (const auto& [shift, symbols] : {std::pair{false, false}, {true, false}, {false, true}})
  {
    TextEntry entry;
    entry.shift = shift;
    entry.symbols = symbols;
    for (int row = 0; row < TEXT_KEY_ROWS; ++row)
    {
      EXPECT_LE(GetTextKeys(entry, row).size(), 10u);
      // Not insert_range: GCC 14, which builds the Linux packages, has none.
      const auto row_keys = GetTextKeys(entry, row);
      keys.insert(row_keys.begin(), row_keys.end());
    }
  }
  for (char c = ' '; c <= '~'; ++c)
    EXPECT_TRUE(keys.contains(c)) << c;
  EXPECT_TRUE(GetTextKeys({}, -1).empty());
  EXPECT_TRUE(GetTextKeys({}, TEXT_KEY_ROWS).empty());
}

TEST(VROnline, TypesAndForgets)
{
  TextEntry entry;
  entry.purpose = TextPurpose::AchievementsPassword;
  entry.user = "player";
  entry.Type(KEY_SHIFT);
  entry.Type('A');
  EXPECT_FALSE(entry.shift);
  entry.Type('b');
  entry.Type('c');
  entry.Type(KEY_BACKSPACE);
  entry.Type(KEY_SYMBOLS);
  entry.Type('!');
  EXPECT_EQ(entry.text, "Ab!");
  EXPECT_EQ(entry.GetShown(), "•••");
  entry.show = true;
  EXPECT_EQ(entry.GetShown(), "Ab!");
  entry.Paste("  key\n123 \r\n");
  EXPECT_EQ(entry.text, "key123");
  entry.Paste(std::string(1000, 'x'));
  EXPECT_EQ(entry.text.size(), MAX_TEXT_ENTRY);
  entry.Type('y');
  EXPECT_EQ(entry.text.size(), MAX_TEXT_ENTRY);
  EXPECT_EQ(entry.Take().size(), MAX_TEXT_ENTRY);
  EXPECT_EQ(entry, TextEntry{});
}

TEST(VROnline, EveryKeyCanBePressed)
{
  MenuState state;
  state.tab = MenuTab::Online;
  state.page = MenuPage::TextEntry;
  state.can_paste = true;
  state.text.purpose = TextPurpose::AchievementsPassword;
  state.text.text = "secret";
  for (const bool symbols : {false, true})
  {
    state.text.symbols = symbols;
    const auto widgets = VrMenu::Layout(state);
    for (const MenuWidget& w : widgets)
    {
      EXPECT_FALSE(w.label.contains("secret"));
      if (w.item == MenuItem::TextKey || w.item == MenuItem::TextShow ||
          w.item == MenuItem::TextPaste || w.item == MenuItem::Back)
      {
        EXPECT_EQ(VrMenu::At(widgets, w.rect.Cx(), w.rect.Cy()), &w) << w.label;
      }
    }
  }
  EXPECT_FALSE(VrMenu::GetList(state));
}

TEST(VROnline, TheSectionHasItsAccounts)
{
  MenuState state;
  state.tab = MenuTab::Online;
  state.online.has_achievements = true;
  const auto find = [&](MenuItem item) {
    for (const float scroll : {0.0f, VrMenu::GetList(state)->bar.max_scroll})
    {
      state.scroll[static_cast<std::size_t>(MenuSection::Online)] = scroll;
      const auto widgets = VrMenu::Layout(state);
      const auto it = std::ranges::find(widgets, item, &MenuWidget::item);
      if (it != widgets.end() && VrMenu::At(widgets, it->rect.Cx(), it->rect.Cy()) == &*it)
        return std::pair{it->value, it->tooltip};
    }
    return std::pair<std::string, std::string>{};
  };
  EXPECT_EQ(find(MenuItem::AchievementsAccount).first, "Sign In");
  EXPECT_EQ(find(MenuItem::SteamGridDbKey).first, "Add");
  state.online.achievements_user = "Player";
  state.online.has_steamgriddb_key = true;
  EXPECT_EQ(find(MenuItem::AchievementsAccount).first, "Sign Out");
  EXPECT_TRUE(find(MenuItem::AchievementsAccount).second.contains("Player"));
  EXPECT_EQ(find(MenuItem::SteamGridDbKey).first, "Remove");
  EXPECT_EQ(find(MenuItem::DownloadThumbnails).first, "Download");
  state.online.thumbnails_percent = 42;
  state.scroll[static_cast<std::size_t>(MenuSection::Online)] =
      VrMenu::GetList(state)->bar.max_scroll;
  const auto widgets = VrMenu::Layout(state);
  const auto download =
      std::ranges::find(widgets, MenuItem::DownloadThumbnails, &MenuWidget::item);
  ASSERT_NE(download, widgets.end());
  EXPECT_EQ(download->value, "Downloading \u00b7 42%");
  EXPECT_TRUE(download->disabled);
}

TEST(VROnline, TheKeyIsInItsOwnFile)
{
  const std::string before = File::GetUserPath(D_USER_IDX);
  const std::string folder = File::CreateTempDir();
  ASSERT_FALSE(folder.empty());
  UICommon::SetUserDirectory(folder);
  File::CreateFullPath(File::GetUserPath(D_CONFIG_IDX));
  EXPECT_TRUE(SetSteamGridDbKey(" made-up-key\n"));
  EXPECT_EQ(GetSteamGridDbKey(), "made-up-key");
  EXPECT_TRUE(GetOnlineView().has_steamgriddb_key);
  EXPECT_TRUE(File::Exists(File::GetUserPath(D_CONFIG_IDX) + "SteamGridDB.key"));
  EXPECT_TRUE(SetSteamGridDbKey({}));
  EXPECT_FALSE(GetOnlineView().has_steamgriddb_key);
  EXPECT_FALSE(File::Exists(File::GetUserPath(D_CONFIG_IDX) + "SteamGridDB.key"));
  UICommon::SetUserDirectory(before);
  File::DeleteDirRecursively(folder);
}

TEST(VROnline, TheRomMPageFits)
{
  MenuState state;
  state.tab = MenuTab::Online;
  state.page = MenuPage::RomM;
  state.online.has_romm = true;
  RomMView& romm = state.online.romm;
  romm.server = "romm.example:8443";

  std::vector<RomMView> views;
  views.push_back(romm);
  romm.connecting = true;
  romm.code = "ABCD2345";
  romm.code_address = "https://romm.example:8443/a/long/base/pair/device";
  views.push_back(romm);
  romm = {.server = romm.server, .signed_in = true, .loading = true};
  views.push_back(romm);
  romm.loading = false;
  romm.total = 1000 * ROMM_PER_PAGE;
  romm.page = 999;
  romm.search = "a search that is much longer than its button";
  for (int i = 0; i < ROMM_PER_PAGE; ++i)
  {
    romm.games.push_back({.name = fmt::format("{} A Game With Quite a Long Name, and a Subtitle of Its Own "
                                              "That Goes On (USA) (Rev 1)", i),
                          .size = u64{1459978240} * static_cast<u64>(i),
                          .state = i == 1 ? RomMGame::State::Present :
                                   i == 2 ? RomMGame::State::Unplayable :
                                            RomMGame::State::Ready});
  }
  romm.is_downloading = true;
  romm.downloading = 3;
  romm.percent = 42;
  views.push_back(romm);

  const char* const folder = std::getenv("BOTOVR_MENU_PICTURES");
  for (std::size_t v = 0; v < views.size(); ++v)
  {
    romm = views[v];
    const std::vector<MenuWidget> widgets = VrMenu::Layout(state);
    std::vector<const MenuWidget*> page;
    for (const MenuWidget& w : widgets)
    {
      EXPECT_GE(w.rect.y0, 0.0f);
      EXPECT_LE(w.rect.x1, VrMenu::WIDTH);
      EXPECT_LE(w.rect.y1, VrMenu::HEIGHT);
      if (w.item != MenuItem::None && w.kind != MenuWidget::Kind::Rail)
        page.push_back(&w);
    }
    for (std::size_t i = 0; i < page.size(); ++i)
    {
      for (std::size_t j = i + 1; j < page.size(); ++j)
      {
        const auto &a = page[i]->rect, &b = page[j]->rect;
        EXPECT_FALSE(a.x0 < b.x1 && b.x0 < a.x1 && a.y0 < b.y1 && b.y0 < a.y1) << v << i << j;
      }
    }
    if (folder)
    {
      FrameXr::Menu::Kit kit(1.5f);
      FrameXr::Menu::Canvas canvas;
      canvas.Init(static_cast<int>(VrMenu::WIDTH * 1.5f), static_cast<int>(VrMenu::HEIGHT * 1.5f));
      VrMenu::Draw(&kit, &canvas, state, [](const std::string&) { return nullptr; });
      Common::SavePNG(fmt::format("{}/romm{}.png", folder, v),
                      reinterpret_cast<const u8*>(canvas.px.data()), Common::ImageByteFormat::RGBA,
                      static_cast<u32>(canvas.w), static_cast<u32>(canvas.h),
                      static_cast<u32>(canvas.w) * 4);
    }
  }
}

TEST(VROnline, EveryUnlockSoundCanBePressed)
{
  MenuState state;
  state.tab = MenuTab::Online;
  state.page = MenuPage::UnlockSounds;
  state.online.has_achievements = true;
  state.online.unlock_sounds = {8, 11};
  for (const bool wii : {false, true})
  {
    state.unlock_sounds_wii = wii;
    const auto widgets = VrMenu::Layout(state);
    int count = 0;
    for (const MenuWidget& w : widgets)
    {
      if (w.item != MenuItem::UnlockSoundChoice && w.item != MenuItem::UnlockSoundConsole)
        continue;
      EXPECT_EQ(VrMenu::At(widgets, w.rect.Cx(), w.rect.Cy()), &w) << w.label;
      EXPECT_LE(w.rect.y1, VrMenu::HEIGHT - 24.0f) << w.label;
      if (w.item == MenuItem::UnlockSoundChoice)
      {
        EXPECT_EQ(w.active, w.index == (wii ? 11 : 8)) << w.label;
        ++count;
      }
    }
    EXPECT_EQ(count, 15);
  }
}

#ifdef USE_RETRO_ACHIEVEMENTS
TEST(VROnline, KnowsTailnetAddresses)
{
  using UICommon::IsTailnetAddress;
  EXPECT_TRUE(IsTailnetAddress("https://pc.tail1234.ts.net:8444/api/roms?x=1"));
  EXPECT_TRUE(IsTailnetAddress("https://user@PC.Tail1234.TS.net"));
  EXPECT_TRUE(IsTailnetAddress("http://100.64.0.1:8080"));
  EXPECT_TRUE(IsTailnetAddress("100.127.255.255"));
  EXPECT_FALSE(IsTailnetAddress("http://100.128.0.1"));
  EXPECT_FALSE(IsTailnetAddress("http://100.63.0.1"));
  EXPECT_FALSE(IsTailnetAddress("https://romm.example/pc.ts.net"));
  EXPECT_FALSE(IsTailnetAddress("https://ts.net.example"));
  EXPECT_FALSE(IsTailnetAddress("https://192.168.0.12:8080"));
  EXPECT_FALSE(IsTailnetAddress("https://[fd7a:115c:a1e0::1]:8444"));
  EXPECT_FALSE(IsTailnetAddress(""));
}

// By hand: BOTOVR_TAILNET_TEST is the address of a page on a tailnet server, with a SOCKS proxy
// listening on 127.0.0.1:1055 (Tailscale's own without a network device, or a stand-in).
TEST(VROnline, ReachesATailnetServer)
{
  const char* const address = std::getenv("BOTOVR_TAILNET_TEST");
  if (!address)
    GTEST_SKIP() << "BOTOVR_TAILNET_TEST is not set";
  ASSERT_TRUE(UICommon::IsTailnetAddress(address));
  OnlineLibrary::HttpRequest request;
  request.url = address;
  const OnlineLibrary::HttpResponse answer = UICommon::OnlineRequest(request);
  EXPECT_EQ(answer.status, 200);
  EXPECT_FALSE(answer.body.empty());
}

// With a real account, by hand: BOTOVR_RA_TEST is a folder with "login" (the name, then the password,
// a line each). The session is left in its Config folder, as the app leaves it.
TEST(VROnline, SignsInToRetroAchievements)
{
  const char* const folder = std::getenv("BOTOVR_RA_TEST");
  if (!folder)
    GTEST_SKIP() << "BOTOVR_RA_TEST is not set";
  std::string login;
  ASSERT_TRUE(File::ReadFileToString(std::string(folder) + "/login", login));
  const std::size_t line = login.find('\n');
  ASSERT_NE(line, std::string::npos);

  const std::string before = File::GetUserPath(D_USER_IDX);
  UICommon::SetUserDirectory(folder);
  File::CreateFullPath(File::GetUserPath(D_CONFIG_IDX));
  File::CreateFullPath(File::GetUserPath(D_RETROACHIEVEMENTSCACHE_IDX));
  Config::Init();
  Config::AddLayer(ConfigLoaders::GenerateBaseConfigLoader());
  SignInToAchievements(login.substr(0, line), login.substr(line + 1));
  for (int i = 0; i < 300 && GetOnlineView().signing_in; ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  std::this_thread::sleep_for(std::chrono::seconds(3));
  EXPECT_FALSE(GetOnlineView().signing_in);
  EXPECT_FALSE(GetOnlineView().achievements_user.empty());
  // Never the token itself in a message.
  EXPECT_TRUE(!Config::Get(Config::RA_API_TOKEN).empty());
  AchievementManager::GetInstance().Shutdown();
  Config::Save();
  Config::Shutdown();
  UICommon::SetUserDirectory(before);
}
#endif
