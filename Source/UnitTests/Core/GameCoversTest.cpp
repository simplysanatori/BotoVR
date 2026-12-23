// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#ifdef __linux__
#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <fmt/format.h>

#include <gtest/gtest.h>

#include "Common/Buffer.h"
#include "Common/FileUtil.h"
#include "Common/Image.h"
#include "UICommon/GameCovers.h"
#include "UICommon/GameFile.h"
#include "UICommon/UICommon.h"

using namespace UICommon;

namespace
{
CoverQuery Query(std::string file, std::string title = {})
{
  return {.game_id = "RSBE01",
          .system = CoverSystem::Wii,
          .region = DiscIO::Region::NTSC_U,
          .file_name = std::move(file),
          .title = std::move(title)};
}

CoverQuery N64Query(std::string file, std::string title)
{
  return {.game_id = "N64CZLE",
          .system = CoverSystem::N64,
          .region = DiscIO::Region::NTSC_U,
          .file_name = std::move(file),
          .title = std::move(title)};
}
}  // namespace

TEST(GameCovers, NamesFromFile)
{
  const auto names = LibretroNames(Query("Kirby's Epic Yarn (USA) (En,Fr,Es) (Rev 2).nkit.iso"));
  const std::vector<std::string> expected{"Kirby's Epic Yarn (USA) (En,Fr,Es) (Rev 2)",
                                          "Kirby's Epic Yarn (USA) (En,Fr,Es)",
                                          "Kirby's Epic Yarn (USA)"};
  EXPECT_EQ(names, expected);
}

TEST(GameCovers, NamesFromTitle)
{
  const auto names = LibretroNames(Query("brawl.rvz", "Fire Emblem: Radiant Dawn"));
  ASSERT_EQ(names.size(), 3u);
  EXPECT_EQ(names[0], "Fire Emblem - Radiant Dawn (USA)");
  EXPECT_EQ(LibretroNames(Query("x.iso", "Who? / What"))[0], "Who_ _ What (USA)");
  EXPECT_TRUE(LibretroNames(Query("x.iso")).empty());
}

TEST(GameCovers, N64Names)
{
  EXPECT_EQ(LibretroNames(N64Query("The Legend of Zelda - Ocarina of Time (USA) (Rev 2).z64",
                                   "The Legend of Zelda - Ocarina of Time")),
            (std::vector<std::string>{"Legend of Zelda, The - Ocarina of Time (USA) (Rev 2)",
                                      "Legend of Zelda, The - Ocarina of Time (USA)"}));
  EXPECT_EQ(LibretroNames(N64Query("The New Tetris (USA).z64", "The New Tetris"))[0],
            "New Tetris, The (USA)");
  EXPECT_EQ(LibretroNames(N64Query("a.n64", "Super Mario 64")),
            (std::vector<std::string>{"Super Mario 64 (USA)"}));
  CoverQuery pal = N64Query("mario.v64", "Super Mario 64");
  pal.region = DiscIO::Region::PAL;
  EXPECT_EQ(LibretroNames(pal), (std::vector<std::string>{"Super Mario 64 (Europe)",
                                                          "Super Mario 64 (Europe) (En,Fr,De)"}));
  EXPECT_EQ(CoverUrls(N64Query("Super Mario 64 (USA).z64", {})),
            (std::vector<std::string>{
                "https://raw.githubusercontent.com/libretro-thumbnails/Nintendo_-_Nintendo_64/"
                "master/Named_Boxarts/Super%20Mario%2064%20%28USA%29.png"}));
  // A disc's names are as before.
  EXPECT_EQ(LibretroNames(Query("The Game (USA).iso"))[0], "The Game (USA)");
}

TEST(GameCovers, Urls)
{
  const auto urls = CoverUrls(Query("A & B (USA).rvz"));
  ASSERT_EQ(urls.size(), 1u);
  for (const std::string& url : CoverUrls(Query("brawl.rvz", "Fire Emblem: Radiant Dawn")))
  {
    EXPECT_TRUE(url.starts_with("https://raw.githubusercontent.com/libretro-thumbnails/"));
    EXPECT_FALSE(url.contains("gametdb"));
  }
  EXPECT_EQ(urls.back(), "https://raw.githubusercontent.com/libretro-thumbnails/Nintendo_-_Wii/"
                         "master/Named_Boxarts/A%20_%20B%20%28USA%29.png");
}

TEST(GameCovers, KnownNames)
{
  const auto names = ParseCoverNames("RSBE01 BT Brawl (USA)\nRSBE01 L Brawl (USA) (Rev 1)\n\nbad\nx y\n"
                                     "RMCP01 L Mario Kart (Europe)");
  ASSERT_EQ(names.size(), 2u);
  const auto& brawl = names.at("RSBE01");
  EXPECT_EQ(brawl[static_cast<size_t>(CoverKind::Box)], "Brawl (USA)");
  EXPECT_EQ(brawl[static_cast<size_t>(CoverKind::Title)], "Brawl (USA)");
  EXPECT_EQ(brawl[static_cast<size_t>(CoverKind::Snap)], "");
  EXPECT_EQ(brawl[static_cast<size_t>(CoverKind::Logo)], "Brawl (USA) (Rev 1)");
  EXPECT_EQ(names.at("RMCP01")[static_cast<size_t>(CoverKind::Logo)], "Mario Kart (Europe)");

  // First, once, and the guesses after it.
  const CoverQuery query = Query("x.iso", "Brawl");
  EXPECT_EQ(CoverUrls(query, "Brawl (USA)"), CoverUrls(query));
  const auto urls = CoverUrls(query, "Other (USA)");
  EXPECT_EQ(urls.size(), CoverUrls(query).size() + 1);
  EXPECT_TRUE(urls.front().ends_with("/Other%20%28USA%29.png"));
}

TEST(GameCovers, OtherPictures)
{
  CoverQuery query = Query("A (USA).rvz");
  query.kind = CoverKind::Title;
  EXPECT_TRUE(CoverUrls(query).back().ends_with("/master/Named_Titles/A%20%28USA%29.png"));
  query.kind = CoverKind::Snap;
  EXPECT_TRUE(CoverUrls(query).back().ends_with("/master/Named_Snaps/A%20%28USA%29.png"));
  EXPECT_TRUE(GetCoverPath("RSBE01").ends_with("RSBE01.png"));
  EXPECT_TRUE(GetCoverPath("RSBE01", CoverKind::Title).ends_with("RSBE01.title.png"));
  EXPECT_TRUE(GetCoverPath("RSBE01", CoverKind::Snap).ends_with("RSBE01.snap.png"));
  query.kind = CoverKind::Logo;
  EXPECT_NE(CoverUrls(query).front().find("/Named_Logos/"), std::string::npos);
  EXPECT_TRUE(GetCoverPath("RSBE01", CoverKind::Logo).ends_with("RSBE01.logo.png"));
}

TEST(GameCovers, NeedsCover)
{
  const CoverState bare{.game_id = "RSBE01"};
  EXPECT_TRUE(NeedsCover(bare));
  EXPECT_FALSE(NeedsCover({.game_id = "RSBE01", .has_custom = true}));
  EXPECT_FALSE(NeedsCover({.game_id = "RSBE01", .has_cached = true}));
  EXPECT_FALSE(NeedsCover({.game_id = "RSBE01", .known_missing = true}));
  EXPECT_TRUE(NeedsCover({.game_id = "RSBE01", .has_cached = true, .needs_banner = true}));
  EXPECT_FALSE(NeedsCover({.game_id = "../x", .needs_banner = true}));
  EXPECT_FALSE(NeedsCover({}));
  EXPECT_FALSE(NeedsCover({.game_id = "../x"}));
}

TEST(GameCovers, Links)
{
  EXPECT_EQ(*LinkTarget("https://h/a/b.png", "C D.png"), "https://h/a/C%20D.png");
  EXPECT_FALSE(LinkTarget("https://h/a/b.png", "../C.png"));
  EXPECT_FALSE(LinkTarget("https://h/a/b.png", "404: Not Found"));
}

TEST(GameCovers, Store)
{
  const std::string dir = File::CreateTempDir();
  const std::string source = dir + "/in.png";
  const std::vector<u8> pixels(512 * 719 * 4, 200);
  ASSERT_TRUE(Common::SavePNG(source, pixels.data(), Common::ImageByteFormat::RGBA, 512, 719,
                              512 * 4));
  std::string png;
  ASSERT_TRUE(File::ReadFileToString(source, png));
  const std::span<const u8> bytes{reinterpret_cast<const u8*>(png.data()), png.size()};
  ASSERT_TRUE(StoreCover(bytes, dir + "/out.png"));

  std::string out;
  ASSERT_TRUE(File::ReadFileToString(dir + "/out.png", out));
  Common::UniqueBuffer<u8> image;
  u32 width = 0;
  u32 height = 0;
  ASSERT_TRUE(Common::LoadPNG({reinterpret_cast<const u8*>(out.data()), out.size()}, &image,
                              &width, &height));
  EXPECT_EQ(width, 256u);
  EXPECT_EQ(height, 359u);
  EXPECT_EQ(image[0], 200);

  EXPECT_FALSE(StoreCover(bytes.first(40), dir + "/bad.png"));
  EXPECT_FALSE(StoreCover({}, dir + "/bad.png"));
  EXPECT_FALSE(File::Exists(dir + "/bad.png"));
  File::DeleteDirRecursively(dir);
}

TEST(GameCovers, PicksAGridItCanStore)
{
  using OnlineLibrary::SteamGridDB::Grid;
  EXPECT_FALSE(PickGrid({}));
  const std::vector<Grid> grids{{.id = 1, .style = "alternate", .mime = "image/jpeg"},
                                {.id = 2, .style = "blurred", .mime = "image/png"},
                                {.id = 3, .style = "alternate", .mime = "image/png"},
                                {.id = 4, .style = "alternate", .mime = "image/png"},
                                {.id = 5, .style = "something new", .mime = "image/png"}};
  EXPECT_EQ(PickGrid(grids)->id, 3);
  EXPECT_EQ(PickGrid(std::vector(grids.begin(), grids.begin() + 2))->id, 2);
  EXPECT_FALSE(PickGrid({grids[0], grids[4]}));
}

#ifdef __linux__
namespace
{
// A web server on this machine, with files by their path.
class PictureServer
{
public:
  explicit PictureServer(std::map<std::string, std::string> files) : m_files(std::move(files))
  {
    m_socket = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    EXPECT_EQ(bind(m_socket, reinterpret_cast<sockaddr*>(&address), sizeof(address)), 0);
    EXPECT_EQ(listen(m_socket, 4), 0);
    socklen_t size = sizeof(address);
    getsockname(m_socket, reinterpret_cast<sockaddr*>(&address), &size);
    SetCoverServer(fmt::format("http://127.0.0.1:{}", ntohs(address.sin_port)));
    m_thread = std::thread(&PictureServer::Run, this);
  }
  ~PictureServer()
  {
    SetCoverServer({});
    shutdown(m_socket, SHUT_RDWR);
    m_thread.join();
    close(m_socket);
  }
  // The paths that were asked for since the last call.
  std::vector<std::string> TakeAsked()
  {
    std::lock_guard lock(m_mutex);
    return std::exchange(m_asked, {});
  }

private:
  void Run()
  {
    for (int client; (client = accept4(m_socket, nullptr, nullptr, SOCK_CLOEXEC)) >= 0;
         close(client))
    {
      const timeval wait{5, 0};
      setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof(wait));
      std::string request;
      char buffer[4096];
      while (!request.contains("\r\n\r\n"))
      {
        const ssize_t size = recv(client, buffer, sizeof(buffer), 0);
        if (size <= 0)
          break;
        request.append(buffer, static_cast<size_t>(size));
      }
      const size_t start = request.find(' ') + 1;
      const std::string path = request.substr(start, request.find(' ', start) - start);
      {
        std::lock_guard lock(m_mutex);
        m_asked.push_back(path);
      }
      const auto file = m_files.find(path);
      const std::string body = file == m_files.end() ? "404: Not Found" : file->second;
      const std::string answer =
          fmt::format("HTTP/1.1 {}\r\nContent-Length: {}\r\nConnection: close\r\n\r\n",
                      file == m_files.end() ? "404 Not Found" : "200 OK", body.size()) +
          body;
      send(client, answer.data(), answer.size(), MSG_NOSIGNAL);
    }
  }

  const std::map<std::string, std::string> m_files;
  std::mutex m_mutex;
  std::vector<std::string> m_asked;
  int m_socket = -1;
  std::thread m_thread;
};
}  // namespace

TEST(GameCovers, N64FromAServer)
{
  const std::string dir = File::CreateTempDir();
  const std::string user = File::GetUserPath(D_USER_IDX);
  UICommon::SetUserDirectory(dir);
  File::CreateFullPath(File::GetUserPath(D_COVERCACHE_IDX));
  const std::vector<u8> pixels(64 * 48 * 4, 200);
  ASSERT_TRUE(Common::SavePNG(dir + "/in.png", pixels.data(), Common::ImageByteFormat::RGBA, 64, 48,
                              64 * 4));
  std::string png;
  ASSERT_TRUE(File::ReadFileToString(dir + "/in.png", png));

  // A cartridge with only a header, whose own code is in it.
  std::string rom(0x1000, '\0');
  rom.replace(0, 4, "\x80\x37\x12\x40");
  rom.replace(0x20, 9, "THE GAME ");
  rom.replace(0x3B, 4, "CZLE");
  const std::string rom_path = dir + "/The Game - Part (USA) (Rev 2).z64";
  ASSERT_TRUE(File::WriteStringToFile(rom_path, rom));
  const GameFile game(rom_path);
  ASSERT_TRUE(game.IsValid());
  EXPECT_EQ(game.GetCoverID(), "N64CZLE");
  EXPECT_EQ(game.GetGameTDBID(), "");
  EXPECT_TRUE(NeedsCover(game.GetCoverState()));

  const std::string folder = "/Nintendo_-_Nintendo_64/master/";
  const std::string rev = "Game%2C%20The%20-%20Part%20%28USA%29%20%28Rev%202%29.png";
  const std::string plain = "Game%2C%20The%20-%20Part%20%28USA%29.png";
  {
    PictureServer server({{folder + "Named_Boxarts/" + plain, png},
                          {folder + "Named_Titles/" + rev, "Game, The - Part (USA).png"},
                          {folder + "Named_Titles/" + plain, png}});
    // The file's name first, then without its revision.
    EXPECT_TRUE(game.DownloadCover(CoverKind::Box));
    EXPECT_EQ(server.TakeAsked(), (std::vector<std::string>{folder + "Named_Boxarts/" + rev,
                                                            folder + "Named_Boxarts/" + plain}));
    EXPECT_TRUE(File::Exists(GetCoverPath("N64CZLE")));
    EXPECT_FALSE(NeedsCover({.game_id = "N64CZLE", .has_cached = true}));
    EXPECT_TRUE(game.GetCoverState().has_cached);
    EXPECT_TRUE(game.DownloadCover(CoverKind::Box));
    EXPECT_TRUE(server.TakeAsked().empty());

    // A revision's picture is often a link to the first one's.
    EXPECT_TRUE(game.DownloadCover(CoverKind::Title));
    EXPECT_EQ(server.TakeAsked(), (std::vector<std::string>{folder + "Named_Titles/" + rev,
                                                            folder + "Named_Titles/" + plain}));

    // One that is not there is not asked for again.
    EXPECT_FALSE(game.DownloadCover(CoverKind::Logo));
    EXPECT_EQ(server.TakeAsked().size(), 2u);
    EXPECT_FALSE(game.DownloadCover(CoverKind::Logo));
    EXPECT_TRUE(server.TakeAsked().empty());
  }
  UICommon::SetUserDirectory(user);
  File::DeleteDirRecursively(dir);
}
#endif
