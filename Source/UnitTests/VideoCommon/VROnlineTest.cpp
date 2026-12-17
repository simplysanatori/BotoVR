// Copyright 2026 Boto VR contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <set>
#include <string>

#include <gtest/gtest.h>

#include "Common/FileUtil.h"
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
      keys.insert_range(GetTextKeys(entry, row));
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
