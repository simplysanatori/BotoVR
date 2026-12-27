// Copyright 2026 Boto VR contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "UICommon/RomMSession.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

#include <fmt/format.h>

#include "Common/CommonPaths.h"
#include "Common/Event.h"
#include "Common/FileUtil.h"
#include "Common/Random.h"
#include "Common/StringUtil.h"
#include "Common/Version.h"
#include "Common/WorkQueueThread.h"

#include "Core/Config/MainSettings.h"
#include "Core/Core.h"
#include "Core/System.h"

#include "UICommon/OnlineHttp.h"

#include "VideoCommon/VR/FrameUI/GamesHost.h"
#include "VideoCommon/VR/FrameUI/Online.h"
#include "VideoCommon/VR/FrameUI/VrUi.h"

namespace UICommon::RomM
{
namespace
{
namespace Api = OnlineLibrary::RomM;
using OnlineLibrary::ErrorCode;
using VR::UI::RomMGame;
using VR::UI::RomMView;
using VR::UI::VrUi;

// Server, token and this install's name for the server, a line each.
constexpr const char* ACCOUNT_FILE = "RomM.key";

struct Account
{
  std::string server;
  std::string token;
  std::string device;
};

struct BrowseJob
{
  enum class Kind
  {
    SignIn,
    List,
  };
  Kind kind = Kind::List;
  u32 serial = 0;  // an older one than the newest is skipped
  int console = 0;  // in ROMM_CONSOLES
  int page = 0;
  std::string search;
};

struct DownloadJob
{
  Api::Rom rom;
  std::string directory;
  bool new_directory = false;
};

std::mutex s_mutex;
Account s_account;
RomMView s_view;
std::vector<Api::Rom> s_roms;  // of the view's games
std::array<std::optional<s64>, VR::UI::ROMM_CONSOLES.size()> s_platforms;
bool s_platforms_read = false;
s64 s_download_id = 0;

std::atomic<u32> s_serial = 0;
std::atomic<bool> s_stop = false;
std::atomic<bool> s_cancel_download = false;
Common::Event s_wake;  // of the wait between two questions about the code

std::optional<Common::WorkQueueThread<BrowseJob>> s_browse_thread;
std::optional<Common::WorkQueueThread<DownloadJob>> s_download_thread;

std::string GetAccountPath()
{
  return File::GetUserPath(D_CONFIG_IDX) + ACCOUNT_FILE;
}

// With s_mutex.
void SaveAccount()
{
  VR::UI::WritePrivateFile(GetAccountPath(), s_account.server + '\n' + s_account.token + '\n' +
                                                 s_account.device + '\n');
}

std::string MakeDeviceName()
{
  std::array<u8, 16> bytes;
  Common::Random::Generate(bytes.data(), bytes.size());
  std::string name = "botovr-";
  for (const u8 b : bytes)
    name += fmt::format("{:02x}", b);
  return name;
}

const char* Describe(ErrorCode code)
{
  switch (code)
  {
  case ErrorCode::NoConnection:
    return "The Server Does Not Answer";
  case ErrorCode::Unauthorized:
    return "Sign In Again";
  case ErrorCode::Forbidden:
    return "The Server Does Not Allow This";
  case ErrorCode::NotFound:
    return "Not Found on the Server";
  case ErrorCode::RateLimited:
    return "Too Many Requests: Try Again Later";
  case ErrorCode::DiskError:
    return "Could Not Write the File";
  case ErrorCode::Insecure:
    return "The Server Needs an https Address";
  case ErrorCode::InvalidInput:
    return "Not a Server Address";
  default:
    return "The Server's Answer Could Not Be Used";
  }
}

// A client for one job: it is not thread-safe.
OnlineLibrary::Result<Api::Client> MakeClient(const Account& account, u32 serial)
{
  const auto http = [serial](const OnlineLibrary::HttpRequest& request) {
    OnlineLibrary::HttpRequest stoppable = request;
    stoppable.progress = [&request, serial](u64 done, u64 total) {
      return !s_stop && (serial == 0 || serial == s_serial) &&
             (!request.progress || request.progress(done, total));
    };
    return OnlineRequest(stoppable);
  };
  auto client = Api::Client::Create(account.server, http,
                                    {.allow_plain_http = IsLoopback(account.server)});
  if (client && !account.token.empty())
  {
    if (const auto status = client.value().SetToken(account.token); !status)
      return status.error();
  }
  return client;
}

Account GetAccount()
{
  std::lock_guard lock(s_mutex);
  return s_account;
}

// With s_mutex.
void ForgetToken()
{
  s_account.token.clear();
  s_view.signed_in = false;
  s_view.games.clear();
  s_view.total = 0;
  s_roms.clear();
  s_platforms_read = false;
  SaveAccount();
}

void SignIn(const BrowseJob& job)
{
  Account account = GetAccount();
  account.token.clear();
  const auto finish = [&](const char* message) {
    {
      std::lock_guard lock(s_mutex);
      if (job.serial != s_serial)
        return;
      s_view.connecting = false;
      s_view.code.clear();
      s_view.code_address.clear();
    }
    if (message)
      VrUi::PostAnswer(message);
  };

  auto client = MakeClient(account, job.serial);
  if (!client)
    return finish(Describe(client.error().code));
  Api::DeviceInfo device;
  device.client_device_identifier = account.device;
  device.name = "Boto VR";
  device.client = "boto-vr";
  device.client_version = Common::GetScmDescStr().substr(0, 50);
  const auto start =
      client.value().StartDeviceAuth(device, {"me.read", "roms.read", "platforms.read"});
  if (!start)
    return finish(Describe(start.error().code));
  {
    std::lock_guard lock(s_mutex);
    if (job.serial != s_serial)
      return;
    s_view.code = start.value().user_code;
    const std::string& url = start.value().verification_url;
    s_view.code_address = url.substr(0, url.find('?'));
  }

  using Clock = std::chrono::steady_clock;
  const auto end = Clock::now() + std::chrono::seconds(start.value().expires_in);
  u32 interval = start.value().interval;
  int failures = 0;
  while (Clock::now() < end)
  {
    s_wake.WaitFor(std::chrono::seconds(interval));
    if (s_stop || job.serial != s_serial)
      return;
    const auto poll = client.value().PollDeviceAuth(start.value().device_code, interval);
    if (!poll)
    {
      // The player may be a while at it: one lost answer is not the end.
      if (poll.error().code == ErrorCode::NoConnection && ++failures < 5)
        continue;
      return finish(Describe(poll.error().code));
    }
    failures = 0;
    interval = poll.value().interval;
    switch (poll.value().state)
    {
    case Api::DevicePollState::Pending:
    case Api::DevicePollState::SlowDown:
      continue;
    case Api::DevicePollState::Denied:
      return finish("RomM Sign-In Refused");
    case Api::DevicePollState::Expired:
      return finish("The Code Ran Out");
    case Api::DevicePollState::Approved:
    {
      std::lock_guard lock(s_mutex);
      if (job.serial != s_serial)
        return;
      s_account.token = poll.value().token.access_token;
      s_platforms_read = false;
      s_view.signed_in = true;
      SaveAccount();
    }
      return finish("Signed In to RomM");
    }
  }
  finish("The Code Ran Out");
}

void List(const BrowseJob& job)
{
  const Account account = GetAccount();
  const auto fail = [&](ErrorCode code) {
    std::lock_guard lock(s_mutex);
    if (job.serial != s_serial)
      return;
    if (code == ErrorCode::Unauthorized)
      ForgetToken();
    s_view.loading = false;
    s_view.failure = Describe(code);
  };
  auto client = MakeClient(account, job.serial);
  if (!client)
    return fail(client.error().code);

  std::optional<s64> platform;
  bool read = false;
  {
    std::lock_guard lock(s_mutex);
    read = s_platforms_read;
    platform = s_platforms[job.console];
  }
  if (!read)
  {
    const auto platforms = client.value().ListPlatforms();
    if (!platforms)
      return fail(platforms.error().code);
    decltype(s_platforms) found;
    for (const Api::Platform& p : platforms.value())
    {
      const auto console =
          std::ranges::find(VR::UI::ROMM_CONSOLES, p.slug, &VR::UI::RomMConsoleInfo::slug);
      if (console != VR::UI::ROMM_CONSOLES.end())
        found[console - VR::UI::ROMM_CONSOLES.begin()] = p.id;
    }
    platform = found[job.console];
    std::lock_guard lock(s_mutex);
    if (job.serial != s_serial)
      return;
    s_platforms = found;
    s_platforms_read = true;
  }

  Api::RomPage page;
  if (platform)
  {
    auto result = client.value().ListRoms(
        {.platform_id = platform,
         .search = job.search,
         .limit = VR::UI::ROMM_PER_PAGE,
         .offset = static_cast<u32>(job.page) * VR::UI::ROMM_PER_PAGE});
    if (!result)
      return fail(result.error().code);
    page = std::move(result.value());
  }

  std::vector<RomMGame> games;
  const std::vector<std::string> folders = Config::GetIsoPaths();
  for (const Api::Rom& rom : page.items)
  {
    RomMGame game{.name = rom.name.empty() ? rom.fs_name : rom.name, .size = rom.size_bytes};
    if (rom.multi_file || !IsPlayableFile(rom.fs_name))
    {
      game.state = RomMGame::State::Unplayable;
    }
    else if (OnlineLibrary::CheckFileName(rom.fs_name) &&
             std::ranges::any_of(folders, [&](const std::string& folder) {
               return File::Exists(folder + DIR_SEP + rom.fs_name);
             }))
    {
      game.state = RomMGame::State::Present;
    }
    games.push_back(std::move(game));
  }
  std::lock_guard lock(s_mutex);
  if (job.serial != s_serial)
    return;
  s_view.loading = false;
  s_view.failure.clear();
  s_view.total = static_cast<int>(std::min<u64>(page.total, 1000000));
  s_view.games = std::move(games);
  s_roms = std::move(page.items);
}

void Download(const DownloadJob& job)
{
  const auto finish = [&](const std::string& message, bool present) {
    {
      std::lock_guard lock(s_mutex);
      s_view.is_downloading = false;
      for (std::size_t i = 0; present && i < s_roms.size(); ++i)
      {
        if (s_roms[i].id == job.rom.id)
          s_view.games[i].state = RomMGame::State::Present;
      }
      s_download_id = 0;
    }
    if (!message.empty())
      VrUi::PostAnswer(message);
  };

  if (s_stop)
    return;
  if (!File::IsDirectory(job.directory) && !File::CreateFullPath(job.directory + DIR_SEP))
    return finish("Could Not Write the File", false);
  auto client = MakeClient(GetAccount(), 0);
  if (!client)
    return finish(Describe(client.error().code), false);
  const auto result =
      client.value().DownloadRom(job.rom, job.directory, [&job](u64 done, u64 total) {
        if (total == 0)
          total = job.rom.size_bytes;
        if (total != 0)
        {
          std::lock_guard lock(s_mutex);
          s_view.percent = static_cast<int>(std::min<u64>(done * 100 / total, 100));
        }
        return !s_cancel_download && !s_stop;
      });
  if (!result)
  {
    return finish(result.error().code == ErrorCode::Cancelled ? "Download Stopped" :
                                                                Describe(result.error().code),
                  false);
  }
  finish(fmt::format("Downloaded: {}", job.rom.name.empty() ? job.rom.fs_name : job.rom.name), true);
  Core::QueueHostJob(
      [directory = job.directory, is_new = job.new_directory](Core::System&) {
        const VR::UI::GamesHost* const host = VR::UI::GetGamesHost();
        if (!host)
          return;
        if (is_new && host->add_folder)
          host->add_folder(directory);
        else if (host->rescan)
          host->rescan();
      },
      true);
}

void StartSignIn()
{
  BrowseJob job{.kind = BrowseJob::Kind::SignIn};
  {
    std::lock_guard lock(s_mutex);
    if (s_account.server.empty())
      return;
    job.serial = ++s_serial;
    s_view.connecting = true;
    s_view.loading = false;
    s_view.code.clear();
  }
  s_wake.Set();
  s_browse_thread->Push(std::move(job));
}

void SetServer(const std::string& address)
{
  std::string server;
  if (!address.empty())
  {
    const auto normal =
        OnlineLibrary::NormalizeServerUrl(address, {.allow_plain_http = IsLoopback(address)});
    if (!normal)
    {
      VrUi::PostAnswer(Describe(normal.error().code));
      return;
    }
    server = normal.value();
  }
  s_cancel_download = true;
  {
    std::lock_guard lock(s_mutex);
    ++s_serial;
    s_account.server = server;
    ForgetToken();
    const bool downloading = s_view.is_downloading;
    s_view = {};
    s_view.is_downloading = downloading;
    s_view.server = GetHostName(server);
  }
  s_wake.Set();
  if (!server.empty())
    StartSignIn();
}

void ToggleSignIn()
{
  {
    std::lock_guard lock(s_mutex);
    if (s_view.connecting)
    {
      ++s_serial;
      s_view.connecting = false;
      s_view.code.clear();
      s_view.code_address.clear();
      s_wake.Set();
      return;
    }
  }
  StartSignIn();
}

void SignOut()
{
  s_cancel_download = true;
  std::lock_guard lock(s_mutex);
  ++s_serial;
  ForgetToken();
}

void Browse(int console, int page, const std::string& search)
{
  console = std::clamp(console, 0, static_cast<int>(VR::UI::ROMM_CONSOLES.size()) - 1);
  BrowseJob job{.console = console, .page = std::max(page, 0), .search = search};
  {
    std::lock_guard lock(s_mutex);
    if (!s_view.signed_in)
      return;
    job.serial = ++s_serial;
    s_view.console = console;
    s_view.page = job.page;
    s_view.search = search;
    s_view.loading = true;
    s_view.failure.clear();
    s_view.games.clear();
    s_roms.clear();
  }
  s_browse_thread->Push(std::move(job));
}

void StartDownload(int index)
{
  DownloadJob job;
  // The first one that is there; a drive may be unplugged.
  const std::vector<std::string> folders = Config::GetIsoPaths();
  const auto folder = std::ranges::find_if(
      folders, [](const std::string& path) { return File::IsDirectory(path); });
  job.new_directory = folder == folders.end();
  job.directory = job.new_directory ? File::GetUserPath(D_USER_IDX) + "Games" : *folder;
  {
    std::lock_guard lock(s_mutex);
    if (s_view.is_downloading || index < 0 || index >= static_cast<int>(s_roms.size()) ||
        s_view.games[static_cast<std::size_t>(index)].state != RomMGame::State::Ready)
    {
      return;
    }
    job.rom = s_roms[static_cast<std::size_t>(index)];
    s_download_id = job.rom.id;
    s_view.is_downloading = true;
    s_view.percent = 0;
    s_cancel_download = false;
  }
  s_download_thread->Push(std::move(job));
}

RomMView GetView()
{
  std::lock_guard lock(s_mutex);
  RomMView view = s_view;
  for (std::size_t i = 0; view.is_downloading && i < s_roms.size(); ++i)
  {
    if (s_roms[i].id == s_download_id)
      view.downloading = static_cast<int>(i);
  }
  return view;
}
}  // namespace

bool IsPlayableFile(std::string_view file_name)
{
  static constexpr auto EXTENSIONS = std::to_array<std::string_view>(
      {".gcm", ".tgc", ".iso", ".ciso", ".gcz", ".wbfs", ".wia", ".rvz", ".wad", ".dol", ".elf",
       ".z64", ".n64", ".v64", ".wua"});
  const std::size_t dot = file_name.rfind('.');
  if (dot == std::string_view::npos)
    return false;
  std::string extension(file_name.substr(dot));
  Common::ToLower(&extension);
  return std::ranges::find(EXTENSIONS, extension) != EXTENSIONS.end();
}

std::string GetHostName(std::string_view address)
{
  if (const std::size_t scheme = address.find("://"); scheme != std::string_view::npos)
    address.remove_prefix(scheme + 3);
  return std::string(address.substr(0, address.find('/')));
}

bool IsLoopback(std::string_view address)
{
  const std::string host = GetHostName(address);
  const std::string name = host.substr(0, host.rfind(':'));
  return host.find('@') == std::string::npos &&
         (name == "127.0.0.1" || name == "localhost");
}

void Init()
{
  s_stop = false;
  {
    std::lock_guard lock(s_mutex);
    std::string text;
    File::ReadFileToString(GetAccountPath(), text);
    const std::vector<std::string> lines = SplitString(text, '\n');
    const auto line = [&](std::size_t i) { return i < lines.size() ? lines[i] : std::string{}; };
    s_account = {line(0), line(1), line(2)};
    if (s_account.device.empty())
      s_account.device = MakeDeviceName();
    s_view = {};
    s_view.server = GetHostName(s_account.server);
    s_view.signed_in = !s_account.server.empty() && !s_account.token.empty();
  }
  s_browse_thread.emplace("RomM", [](const BrowseJob& job) {
    if (s_stop || job.serial != s_serial)
      return;
    if (job.kind == BrowseJob::Kind::SignIn)
      SignIn(job);
    else
      List(job);
  });
  s_download_thread.emplace("RomM Download", Download);
  VR::UI::SetRomMHost({.set_server = SetServer,
                       .sign_in = ToggleSignIn,
                       .sign_out = SignOut,
                       .browse = Browse,
                       .download = StartDownload,
                       .cancel_download = [] { s_cancel_download = true; },
                       .get_view = GetView});
}

void Shutdown()
{
  if (!s_browse_thread)
    return;
  s_stop = true;
  s_wake.Set();
  s_browse_thread.reset();
  s_download_thread.reset();
}
}  // namespace UICommon::RomM
