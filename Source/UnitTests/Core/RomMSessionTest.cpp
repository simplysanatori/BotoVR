// Copyright 2026 Boto VR contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#include <chrono>
#include <cstdlib>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include "Common/FileUtil.h"
#include "Common/HttpRequest.h"
#include "Common/IOFile.h"
#include "Core/Config/MainSettings.h"
#include "Core/ConfigLoaders/BaseConfigLoader.h"
#include "UICommon/RomMSession.h"
#include "VideoCommon/VR/FrameUI/Online.h"

using namespace UICommon;
using VR::UI::RomMGame;
using VR::UI::RomMView;

TEST(RomMSession, WhatCanBePlayed)
{
  for (const char* const name : {"a.rvz", "A (USA).ISO", "b.wbfs", "c.gcz", "d.wad", "e.z64", "f.N64", "g.v64", "h.wua"})
    EXPECT_TRUE(RomM::IsPlayableFile(name)) << name;
  for (const char* const name : {"a.zip", "a.7z", "rvz", "", "folder", "a.rvz.part"})
    EXPECT_FALSE(RomM::IsPlayableFile(name)) << name;
}

TEST(RomMSession, PlainHttpIsForThisMachine)
{
  EXPECT_TRUE(RomM::IsLoopback("http://127.0.0.1:8080"));
  EXPECT_TRUE(RomM::IsLoopback("http://localhost/romm"));
  EXPECT_FALSE(RomM::IsLoopback("http://127.0.0.1.example.com"));
  EXPECT_FALSE(RomM::IsLoopback("http://localhost@example.com"));
  EXPECT_FALSE(RomM::IsLoopback("http://localhost:80@example.com"));
  EXPECT_FALSE(RomM::IsLoopback("http://192.168.1.4:8080"));
  EXPECT_EQ(RomM::GetHostName("https://romm.example/base"), "romm.example");
}

// With Tools/fake-romm.py.
TEST(RomMSession, EndToEnd)
{
  const char* const server = std::getenv("BOTOVR_ROMM_TEST");
  if (!server)
    GTEST_SKIP() << "BOTOVR_ROMM_TEST is not set";

  const std::string old_user = File::GetUserPath(D_USER_IDX);
  const std::string user = File::CreateTempDir() + "/";
  File::SetUserPath(D_USER_IDX, user);
  File::CreateFullPath(File::GetUserPath(D_CONFIG_IDX));
  const std::string games = user + "My Games";
  File::CreateFullPath(games + "/");
  Config::Init();
  Config::AddLayer(ConfigLoaders::GenerateBaseConfigLoader());
  Config::SetIsoPaths(std::vector<std::string>{games});

  RomM::Init();
  const VR::UI::RomMHost& host = *VR::UI::GetRomMHost();
  const auto wait = [&](const std::function<bool(const RomMView&)>& is_there) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    while (std::chrono::steady_clock::now() < end)
    {
      if (is_there(host.get_view()))
        return true;
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return false;
  };
  const auto idle = [](const RomMView& v) { return !v.loading; };

  // Plain http to another machine is refused before anything is sent.
  host.set_server("http://romm.invalid");
  EXPECT_EQ(host.get_view().server, "");

  host.set_server(server);
  ASSERT_TRUE(wait([](const RomMView& v) { return !v.code.empty(); }));
  EXPECT_EQ(host.get_view().code, "ABCD2345");
  EXPECT_EQ(host.get_view().code_address, std::string(server) + "/pair/device");
  ASSERT_TRUE(wait([](const RomMView& v) { return v.signed_in; }));
  EXPECT_TRUE(host.get_view().code.empty());

  host.browse(0, 0, "");
  ASSERT_TRUE(wait(idle));
  RomMView view = host.get_view();
  EXPECT_EQ(view.failure, "");
  EXPECT_EQ(view.total, 9);
  ASSERT_EQ(view.games.size(), 6u);
  EXPECT_EQ(view.games[0].name, "GC Game 00");

  host.browse(0, 1, "");
  ASSERT_TRUE(wait(idle));
  view = host.get_view();
  ASSERT_EQ(view.games.size(), 3u);
  EXPECT_EQ(view.games[2].state, RomMGame::State::Unplayable);
  host.download(2);
  EXPECT_FALSE(host.get_view().is_downloading);

  host.browse(0, 0, "game 03");
  ASSERT_TRUE(wait(idle));
  ASSERT_EQ(host.get_view().games.size(), 1u);

  // Cut off half way, then gone on with from there.
  const std::string file = games + "/GC Game 03 (USA).rvz";
  const auto done = [](const RomMView& v) { return !v.is_downloading; };
  host.download(0);
  EXPECT_EQ(host.get_view().downloading, 0);
  ASSERT_TRUE(wait(done));
  EXPECT_FALSE(File::Exists(file));
  EXPECT_EQ(File::GetSize(file + ".part"), 2u << 20);
  host.download(0);
  ASSERT_TRUE(wait(done));
  EXPECT_EQ(File::GetSize(file), 4u << 20);
  EXPECT_FALSE(File::Exists(file + ".part"));
  EXPECT_EQ(host.get_view().games[0].state, RomMGame::State::Present);

  // Stopped by the player.
  host.browse(1, 0, "");
  ASSERT_TRUE(wait(idle));
  ASSERT_EQ(host.get_view().games.size(), 1u);
  host.download(0);
  ASSERT_TRUE(wait([](const RomMView& v) { return v.percent > 5; }));
  host.cancel_download();
  ASSERT_TRUE(wait(done));
  EXPECT_FALSE(File::Exists(games + "/Wii Game.wbfs"));

  if (VR::UI::ROMM_CONSOLES.size() > 2)
  {
    host.browse(2, 0, "");
    ASSERT_TRUE(wait(idle));
    ASSERT_EQ(host.get_view().games.size(), 1u);
    EXPECT_EQ(host.get_view().games[0].name, "N64 Game");
    host.download(0);  // cut off half way
    ASSERT_TRUE(wait(done));
    host.download(0);
    ASSERT_TRUE(wait(done));
    EXPECT_TRUE(File::Exists(games + "/N64 Game.z64"));
  }

  if (VR::UI::ROMM_CONSOLES.size() > 3)
  {
    host.browse(3, 0, "");
    ASSERT_TRUE(wait(idle));
    ASSERT_EQ(host.get_view().games.size(), 2u);
    EXPECT_EQ(host.get_view().games[0].name, "Wii U Game");
    EXPECT_EQ(host.get_view().games[1].state, RomMGame::State::Unplayable);
    host.download(0);  // cut off half way
    ASSERT_TRUE(wait(done));
    host.download(0);
    ASSERT_TRUE(wait(done));
    EXPECT_TRUE(File::Exists(games + "/Wii U Game (USA).wua"));
  }

  // Signed in after a restart; the file is the player's alone.
  RomM::Shutdown();
  RomM::Init();
  EXPECT_TRUE(host.get_view().signed_in);
  File::FileInfo info(File::GetUserPath(D_CONFIG_IDX) + "RomM.key");
  EXPECT_TRUE(info.Exists());

  // Taken back on the server.
  Common::HttpRequest().Get(std::string(server) + "/test/revoke");
  host.browse(0, 0, "");
  ASSERT_TRUE(wait(idle));
  EXPECT_FALSE(host.get_view().signed_in);
  EXPECT_EQ(host.get_view().failure, "Sign In Again");

  // Ends while it waits for the code.
  host.sign_in();
  ASSERT_TRUE(wait([](const RomMView& v) { return !v.code.empty(); }));
  const auto start = std::chrono::steady_clock::now();
  RomM::Shutdown();
  EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(2));

  VR::UI::SetRomMHost({});
  Config::Save();
  Config::Shutdown();
  File::DeleteDirRecursively(user);
  File::SetUserPath(D_USER_IDX, old_user);
}
