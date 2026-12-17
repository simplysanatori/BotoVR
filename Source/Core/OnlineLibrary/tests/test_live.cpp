// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 Boto VR contributors

// Runs the RomM client against a real local HTTP server (tests/fake_romm_server.py) through the
// curl host adapter. This is not a real RomM server and proves no compatibility with one.

#include <gtest/gtest.h>

#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

#include "RomM.h"
#include "curl_host.h"

namespace OnlineLibrary {
namespace {

// Starts the fake server, waits for it to answer, and stops it when the fixture ends.
class LiveServer {
 public:
  bool Start(unsigned port) {
    port_ = port;
    pid_ = fork();
    if (pid_ == 0) {
      const std::string script = std::string(ONLINELIBRARY_SOURCE_DIR) + "/tests/fake_romm_server.py";
      const std::string port_text = std::to_string(port);
      execlp("python3", "python3", "-I", script.c_str(), port_text.c_str(), static_cast<char*>(nullptr));
      _exit(127);
    }
    if (pid_ < 0) {
      return false;
    }
    const auto host = TestSupport::MakeCurlHost();
    RomM::Client probe = RomM::Client::Create("http://127.0.0.1:" + std::to_string(port), host, ClientOptions{true}).value();
    for (int attempt = 0; attempt < 100; ++attempt) {
      if (probe.Heartbeat().ok()) {
        return true;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    return false;
  }

  ~LiveServer() {
    if (pid_ > 0) {
      kill(pid_, SIGTERM);
      int status = 0;
      waitpid(pid_, &status, 0);
    }
  }

  std::string Address() const { return "http://127.0.0.1:" + std::to_string(port_); }

 private:
  pid_t pid_ = -1;
  unsigned port_ = 0;
};

std::string Payload() {
  std::string out;
  for (size_t i = 0; i < 5000; ++i) {
    out.push_back(static_cast<char>((i * 7) % 256));
  }
  return out;
}

std::string ReadAll(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

TEST(RomMLive, FullFlowAgainstLocalServer) {
#if !defined(__unix__) && !defined(__APPLE__)
  GTEST_SKIP() << "The live test needs POSIX fork and curl";
#else
  LiveServer server;
  const unsigned port = 20000 + static_cast<unsigned>(getpid() % 20000);
  if (!server.Start(port)) {
    GTEST_SKIP() << "python3 or curl is not available";
  }

  // Plain http is refused without the flag.
  EXPECT_EQ(RomM::Client::Create(server.Address(), TestSupport::MakeCurlHost()).error().code, ErrorCode::Insecure);

  auto client_result = RomM::Client::Create(server.Address(), TestSupport::MakeCurlHost(), ClientOptions{true});
  ASSERT_TRUE(client_result.ok());
  RomM::Client& client = client_result.value();

  auto info = client.Heartbeat();
  ASSERT_TRUE(info.ok());
  EXPECT_EQ(info.value().version, "5.5.2");

  // Calls that need a token fail cleanly before one is set.
  EXPECT_EQ(client.ListPlatforms().error().code, ErrorCode::Unauthorized);

  RomM::DeviceInfo device{"install-live", "Live Test", "example-client", "", ""};
  auto start = client.StartDeviceAuth(device, {"me.read", "roms.read", "platforms.read", "assets.read", "assets.write"});
  ASSERT_TRUE(start.ok());
  EXPECT_EQ(start.value().user_code, "LIVE-1234");

  auto pending = client.PollDeviceAuth(start.value().device_code, start.value().interval);
  ASSERT_TRUE(pending.ok());
  EXPECT_EQ(pending.value().state, RomM::DevicePollState::Pending);
  std::this_thread::sleep_for(std::chrono::seconds(pending.value().interval));
  auto approved = client.PollDeviceAuth(start.value().device_code, pending.value().interval);
  ASSERT_TRUE(approved.ok());
  ASSERT_EQ(approved.value().state, RomM::DevicePollState::Approved);
  ASSERT_TRUE(client.SetToken(approved.value().token.access_token).ok());
  EXPECT_TRUE(client.CheckToken().ok());

  auto platforms = client.ListPlatforms();
  ASSERT_TRUE(platforms.ok());
  ASSERT_EQ(platforms.value().size(), 1u);
  EXPECT_EQ(platforms.value()[0].slug, "nes");

  RomM::RomQuery query;
  query.platform_id = 7;
  auto page = client.ListRoms(query);
  ASSERT_TRUE(page.ok());
  ASSERT_EQ(page.value().items.size(), 2u);
  const RomM::Rom sample = page.value().items[0];
  EXPECT_EQ(sample.fs_name, "Sample Game (USA).bin");

  const std::string dir = (std::filesystem::temp_directory_path() / "olib_live_roms").string();
  std::filesystem::remove_all(dir);
  std::filesystem::create_directories(dir);

  // The server drops the first transfer after 1000 bytes; the second call resumes it.
  auto dropped = client.DownloadRom(sample, dir, nullptr);
  ASSERT_FALSE(dropped.ok());
  EXPECT_EQ(dropped.error().code, ErrorCode::NoConnection);
  EXPECT_EQ(std::filesystem::file_size(dir + "/Sample Game (USA).bin.part"), 1000u);

  auto downloaded = client.DownloadRom(sample, dir, nullptr);
  ASSERT_TRUE(downloaded.ok());
  EXPECT_FALSE(downloaded.value().already_present);
  EXPECT_EQ(ReadAll(dir + "/Sample Game (USA).bin"), Payload());

  auto again = client.DownloadRom(sample, dir, nullptr);
  ASSERT_TRUE(again.ok());
  EXPECT_TRUE(again.value().already_present);

  // A hostile name from the server never touches the disk.
  auto hostile = client.DownloadRom(page.value().items[1], dir, nullptr);
  ASSERT_FALSE(hostile.ok());
  EXPECT_EQ(hostile.error().code, ErrorCode::BadResponse);
  EXPECT_FALSE(std::filesystem::exists(dir + "/../evil.nes"));

  // Saves: upload as a new version, then a second upload to the same slot is a conflict.
  const std::string save_file = dir + "/local.sav";
  { std::ofstream out(save_file, std::ios::binary); out << "save-one"; }
  auto uploaded = client.UploadSave(2, save_file, {"upload.sav", "mednafen_psx_hw", "autosave", ""});
  ASSERT_TRUE(uploaded.ok());
  auto saves = client.ListSaves(2);
  ASSERT_TRUE(saves.ok());
  ASSERT_EQ(saves.value().size(), 1u);
  EXPECT_EQ(saves.value()[0].slot, "autosave");

  { std::ofstream out(save_file, std::ios::binary); out << "save-two"; }
  auto conflict = client.UploadSave(2, save_file, {"upload.sav", "mednafen_psx_hw", "autosave", ""});
  ASSERT_FALSE(conflict.ok());
  EXPECT_EQ(conflict.error().code, ErrorCode::Conflict);

  std::filesystem::remove_all(dir);
#endif
}

}  // namespace
}  // namespace OnlineLibrary
