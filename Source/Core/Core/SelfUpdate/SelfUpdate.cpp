// Copyright 2026 AzaharVR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Core/SelfUpdate/SelfUpdate.h"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <mutex>
#include <optional>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <fmt/format.h>

#if defined(__linux__) && !defined(ANDROID)
#include <cerrno>
#include <climits>
#include <csignal>
#include <fcntl.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#define SELF_UPDATE_POSIX 1
#endif
#if defined(ANDROID)
#include <sys/system_properties.h>
#endif

#include "Common/CommonPaths.h"
#include "Common/Config/Config.h"
#include "Common/FileUtil.h"
#include "Common/HttpRequest.h"
#include "Common/IOFile.h"
#include "Common/Logging/Log.h"
#include "Common/OpenPage.h"
#include "Common/ScopeGuard.h"
#include "Common/StringUtil.h"
#include "Core/Config/UISettings.h"

#include "botovr_update_config.h"
#if BOTOVR_UPDATE_CHECKS_VALUE
#define BOTOVR_UPDATE_CHECKS 1
#endif
#if BOTOVR_UPDATE_TEST_HOOKS_VALUE
#define BOTOVR_UPDATE_TEST_HOOKS 1
#endif

namespace SelfUpdate
{
namespace
{
constexpr std::string_view CURRENT = BOTOVR_UPDATE_VERSION;
constexpr const char* USER_AGENT = "BotoVR";
constexpr u64 MAX_REPLY = 1 << 20;            // GitHub's answer
constexpr u64 MAX_SUMS = 256 << 10;           // SHA256SUMS
constexpr u64 MAX_PACKAGE = 1024ull << 20;    // the release's file
constexpr auto TIMEOUT = std::chrono::seconds{20};

std::mutex s_mutex;  // everything below but the flags
Machine s_machine;
std::optional<Method> s_method;
bool s_started = false;      // Check ran
std::string s_asset;         // the file being downloaded, and its size from the reply (0: not said)
u64 s_asset_size = 0;
std::string s_ready_path;    // Frame: the unpacked release; AppImage: the new file; APK: the file
bool s_apk_taken = false;
std::mutex s_worker_mutex;  // s_worker; the worker never takes it, and s_mutex is not held with it
std::thread s_worker;
std::atomic<bool> s_stop{false};
std::atomic<bool> s_cancel{false};

std::optional<std::string> TestUrl()
{
#ifdef BOTOVR_UPDATE_TEST_HOOKS
  if (const char* url = std::getenv("BOTOVR_UPDATE_TEST_URL"); url && *url)
    return url;
#endif
  return std::nullopt;
}

Platform GetPlatform()
{
#ifdef BOTOVR_UPDATE_TEST_HOOKS
  if (const char* p = std::getenv("BOTOVR_UPDATE_TEST_PLATFORM"))
  {
    const std::string_view name = p;
    if (name == "frame")
      return Platform::Frame;
    if (name == "linuxpc")
      return Platform::LinuxPc;
    if (name == "windows")
      return Platform::Windows;
  }
#endif
  return CurrentPlatform();
}

std::string ApiUrl()
{
  if (const auto test = TestUrl())
    return *test + "/repos/simplysanatori/BotoVR/releases/latest";
  return std::string(API_URL);
}

std::string DownloadBase()
{
  if (const auto test = TestUrl())
    return *test + "/simplysanatori/BotoVR/releases/download";
  return std::string(DOWNLOAD_BASE);
}

bool IsAllowed(const std::string& url)
{
  if (const auto test = TestUrl())
    return url.starts_with(*test + "/");
  return IsGitHubUrl(url);
}

std::string UpdateDir()
{
  return File::GetUserPath(D_CACHE_IDX) + "Update" DIR_SEP;
}

std::string RecordPath()
{
  return UpdateDir() + "check.txt";
}

std::string ReadyPath()
{
  return UpdateDir() + "ready.txt";
}

std::string StagePath()
{
  return UpdateDir() + "stage" DIR_SEP;
}

bool Stopped()
{
  return s_stop || s_cancel;
}

const char* AppImagePath()
{
  const char* path = std::getenv("APPIMAGE");
  return path && *path == '/' ? path : nullptr;
}

#ifdef SELF_UPDATE_POSIX
bool IsWritableDir(const std::string& dir)
{
  return access(dir.c_str(), W_OK | X_OK) == 0;
}

std::string RealPath(const std::string& path)
{
  char buffer[PATH_MAX];
  return realpath(path.c_str(), buffer) ? std::string(buffer) : std::string{};
}
#endif

Method FindMethod()
{
  const Platform platform = GetPlatform();
  switch (platform)
  {
  case Platform::Frame:
  {
#ifdef SELF_UPDATE_POSIX
#ifdef BOTOVR_UPDATE_TEST_HOOKS
    if (std::getenv("BOTOVR_UPDATE_TEST_PLATFORM"))
      return Method::Install;
#endif
    // Only the copy install.sh puts in ~/botovr updates itself; a Dev copy elsewhere is not it.
    const char* home = std::getenv("HOME");
    if (!home || !*home)
      return Method::OpenPage;
    const std::string installed = RealPath(std::string(home) + "/botovr/bin/botovr");
    if (!installed.empty() && installed == RealPath("/proc/self/exe") &&
        IsWritableDir(std::string(home) + "/botovr"))
    {
      return Method::Install;
    }
#endif
    return Method::OpenPage;
  }
  case Platform::Quest:
  {
#ifdef ANDROID
    char maker[PROP_VALUE_MAX] = {};
    __system_property_get("ro.product.manufacturer", maker);
    if (std::string_view(maker).starts_with("HTC") || std::string_view(maker).starts_with("htc"))
      return Method::Manual;
#endif
    return Method::Install;
  }
  case Platform::LinuxPc:
  {
#ifdef SELF_UPDATE_POSIX
    if (const char* appimage = AppImagePath())
    {
      struct stat info;
      std::string dir = appimage;
      dir.erase(dir.rfind('/') + 1);
      if (stat(appimage, &info) == 0 && S_ISREG(info.st_mode) && IsWritableDir(dir))
        return Method::Install;
    }
#endif
    return Method::OpenPage;
  }
  case Platform::Windows:
  case Platform::Other:
    break;
  }
  return Method::OpenPage;
}

Method GetMethodLocked()
{
  if (!s_method)
    s_method = FindMethod();
  return *s_method;
}

std::optional<Package> GetPackage()
{
  return PackageFor(GetPlatform(), GetPlatform() == Platform::LinuxPc && AppImagePath());
}

// The tag is an update here: newer, and the release has what this copy needs.
bool Qualifies(const Release& release, Method method)
{
  const std::optional<Package> package = GetPackage();
  if (!package || !IsNewer(CURRENT, release.tag))
    return false;
  if (!release.Find(AssetName(release.tag, *package)))
  {
    INFO_LOG_FMT(CORE, "Update check: {} has no {} yet", release.tag,
                 AssetName(release.tag, *package));
    return false;
  }
  return method != Method::Install || release.Find(SUMS_NAME);
}

// GitHub's answer: the newer tag ("" for none) and its file's size (0: not said); nullopt when
// there is no answer.
struct Latest
{
  std::string tag;
  u64 size = 0;
};

std::optional<Latest> FetchLatest(Method method)
{
  const std::string url = ApiUrl();
  if (!IsAllowed(url))
    return std::nullopt;
  bool too_big = false;
  Common::HttpRequest http{TIMEOUT, [&too_big](s64, s64 now, s64, s64) {
                             too_big = now > static_cast<s64>(MAX_REPLY);
                             return !too_big && !s_stop;
                           }};
  const auto reply =
      http.Get(url, {{"User-Agent", USER_AGENT}, {"Accept", "application/vnd.github+json"}},
               Common::HttpRequest::AllowedReturnCodes::All);
  if (!reply || too_big)
  {
    INFO_LOG_FMT(CORE, "Update check: no answer");
    return std::nullopt;
  }
  const int code = http.GetLastResponseCode();
  if (code == 404)
    return Latest{};  // no release yet
  if (code != 200)
  {
    INFO_LOG_FMT(CORE, "Update check: status {}", code);
    return std::nullopt;
  }
  const std::optional<Release> release =
      ParseRelease(std::string_view(reinterpret_cast<const char*>(reply->data()), reply->size()));
  if (!release || !Qualifies(*release, method))
    return Latest{};
  const Release::Asset* asset = release->Find(AssetName(release->tag, *GetPackage()));
  return Latest{release->tag, asset ? asset->size : 0};
}

// Downloads `first` into `path`, following GitHub's redirects by hand; each address must be
// GitHub's. `progress` gets the bytes so far and the total (0: not known).
bool Download(std::string url, const std::string& path, u64 cap,
              const std::function<void(u64, u64)>& progress)
{
  for (int hop = 0; hop < 8; ++hop)
  {
    if (!IsAllowed(url))
    {
      WARN_LOG_FMT(CORE, "Update: an address that is not GitHub's");
      return false;
    }
    File::IOFile file(path, "wb");
    if (!file.IsOpen())
      return false;
    bool too_big = false;
    Common::HttpRequest http{TIMEOUT, [&](s64 total, s64 now, s64, s64) {
                               too_big = now > static_cast<s64>(cap) || total > static_cast<s64>(cap);
                               if (progress && now > 0)
                                 progress(static_cast<u64>(now), static_cast<u64>(std::max<s64>(total, 0)));
                               return !too_big && !Stopped();
                             }};
    bool wrote = false;
    std::string redirect;
    const auto page = http.GetToFile(url, &file, &wrote, &redirect, {{"User-Agent", USER_AGENT}});
    const int code = http.GetLastResponseCode();
    file.Close();
    if (!page || too_big || Stopped())
      return false;
    if (wrote && code == 200)
      return true;
    if (code >= 300 && code < 400 && !redirect.empty())
    {
      url = std::move(redirect);
      continue;
    }
    WARN_LOG_FMT(CORE, "Update: status {}", code);
    return false;
  }
  return false;
}

#ifdef SELF_UPDATE_POSIX
std::vector<char*> Pointers(std::vector<std::string>& strings)
{
  std::vector<char*> pointers;
  for (std::string& s : strings)
    pointers.push_back(s.data());
  pointers.push_back(nullptr);
  return pointers;
}

// Starts a program with no terminal and Boto VR's own libraries left out of its environment.
pid_t Spawn(std::vector<std::string> args, bool own_session)
{
  std::vector<std::string> environment = Common::OpenPage::CleanEnvironment(environ);
  const std::vector<char*> argv = Pointers(args);
  const std::vector<char*> envp = Pointers(environment);
  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  Common::ScopeGuard actions_guard([&] { posix_spawn_file_actions_destroy(&actions); });
  posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
  posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
  posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
#ifdef __GLIBC_PREREQ
#if __GLIBC_PREREQ(2, 34)
  posix_spawn_file_actions_addclosefrom_np(&actions, STDERR_FILENO + 1);
#endif
#endif
  posix_spawnattr_t attributes;
  posix_spawnattr_init(&attributes);
  Common::ScopeGuard attributes_guard([&] { posix_spawnattr_destroy(&attributes); });
  sigset_t none;
  sigemptyset(&none);
  posix_spawnattr_setsigmask(&attributes, &none);
  posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETSIGMASK |
                                            (own_session ? POSIX_SPAWN_SETSID : 0));
  pid_t pid = 0;
  if (posix_spawnp(&pid, argv[0], &actions, &attributes, argv.data(), envp.data()) != 0)
    return -1;
  return pid;
}

// tar of the system; stops with the download.
bool Unpack(const std::string& archive, const std::string& dir)
{
  const pid_t pid = Spawn({"tar", "-xzf", archive, "-C", dir, "--no-same-owner"}, false);
  if (pid < 0)
    return false;
  int status = 0;
  while (true)
  {
    const pid_t done = waitpid(pid, &status, WNOHANG);
    if (done == pid)
      break;
    if (done < 0 && errno != EINTR)
      return false;
    if (Stopped())
    {
      kill(pid, SIGKILL);
      waitpid(pid, &status, 0);
      return false;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}
#endif

// What the release's tarball must hold (install.sh's own list).
bool IsWholeRelease(const std::string& dir, const std::string& version)
{
  for (const char* f : {"install.sh", "bin/botovr", "bin/boto-vr", "bin/boto-vr-uninstall",
                        "bin/boto-vr-move-data", "lib/botovr", "share/botovr", "art/portrait.png",
                        "steam-entry.py", "VERSION"})
  {
    if (!File::Exists(dir + f))
      return false;
  }
  std::string text;
  File::ReadFileToString(dir + "VERSION", text);
  return StripWhitespace(text) == version;
}

void ClearStage()
{
  File::Delete(ReadyPath(), File::IfAbsentBehavior::NoConsoleWarning);
  File::DeleteDirRecursively(StagePath());
  for (const File::FSTEntry& entry : File::ScanDirectoryTree(UpdateDir(), false).children)
  {
    if (!entry.isDirectory && entry.virtualName != "check.txt" && entry.virtualName != "apply.sh")
      File::Delete(entry.physicalName, File::IfAbsentBehavior::NoConsoleWarning);
  }
}

void Finish(Failure failure)
{
  std::lock_guard lock(s_mutex);
  if (Stopped() && s_machine.Cancel())
    return;
  s_machine.Fail(failure);
}

// The worker: from the download to Ready.
void RunUpdate(const std::string tag, const std::string asset, const u64 size, const Method method)
{
  const Platform platform = GetPlatform();
  ClearStage();
  File::CreateFullPath(StagePath());
  const std::string base = DownloadBase();

  // SHA256SUMS first: it is small, and without it nothing is installed.
  const std::string sums_path = UpdateDir() + std::string(SUMS_NAME);
  std::string sums;
  if (!Download(AssetUrl(tag, SUMS_NAME, base), sums_path, MAX_SUMS, {}) ||
      !File::ReadFileToString(sums_path, sums))
  {
    Finish(Failure::NotDownloaded);
    return;
  }
  File::Delete(sums_path, File::IfAbsentBehavior::NoConsoleWarning);
  const std::optional<std::string> expected = ParseSha256Sums(sums, asset);
  if (!expected)
  {
    WARN_LOG_FMT(CORE, "Update: SHA256SUMS has no line for {}", asset);
    Finish(Failure::NotDownloaded);
    return;
  }

  std::string target;
  if (platform == Platform::LinuxPc)
  {
    // Beside the AppImage, so it takes its place with a rename.
    const std::string appimage = AppImagePath() ? AppImagePath() : "";
    target = appimage.substr(0, appimage.rfind('/') + 1) + ".botovr-update.AppImage";
  }
  else
  {
    target = StagePath() + asset;
  }
  const bool got = Download(AssetUrl(tag, asset, base), target, MAX_PACKAGE, [](u64 now, u64 total) {
    std::lock_guard lock(s_mutex);
    s_machine.Progress(now, total);
  });
  if (!got || (size != 0 && File::GetSize(target) != size))
  {
    File::Delete(target, File::IfAbsentBehavior::NoConsoleWarning);
    if (got)
      WARN_LOG_FMT(CORE, "Update: {} is not the size the release gives", asset);
    Finish(Failure::NotDownloaded);
    return;
  }
  {
    std::lock_guard lock(s_mutex);
    s_machine.Downloaded();
  }
  const std::optional<std::string> actual = FileSha256Hex(target);
  if (!actual || *actual != *expected)
  {
    WARN_LOG_FMT(CORE, "Update: the SHA-256 of {} is not the release's", asset);
    File::Delete(target, File::IfAbsentBehavior::NoConsoleWarning);
    Finish(Failure::NotDownloaded);
    return;
  }
  INFO_LOG_FMT(CORE, "Update: SHA-256 of {} checked", asset);

  std::string ready = target;
  if (platform == Platform::Frame)
  {
    {
      std::lock_guard lock(s_mutex);
      s_machine.Verified(true);
    }
    const std::string release = StagePath() + "release" DIR_SEP;
    File::CreateFullPath(release);
    bool unpacked = false;
#ifdef SELF_UPDATE_POSIX
    unpacked = Unpack(target, release);
#endif
    File::Delete(target, File::IfAbsentBehavior::NoConsoleWarning);
    if (!unpacked || !IsWholeRelease(release, BareVersion(tag)))
    {
      if (unpacked)
        WARN_LOG_FMT(CORE, "Update: {} is not a whole release", asset);
      File::DeleteDirRecursively(release);
      Finish(Failure::NotInstalled);
      return;
    }
    ready = release;
    std::lock_guard lock(s_mutex);
    s_machine.Extracted();
  }
  else
  {
#ifdef SELF_UPDATE_POSIX
    if (platform == Platform::LinuxPc)
      chmod(target.c_str(), 0755);
#endif
    std::lock_guard lock(s_mutex);
    s_machine.Verified(false);
  }
  (void)method;
  std::lock_guard lock(s_mutex);
  if (Stopped())
  {
    s_machine.Cancel();
    return;
  }
  s_ready_path = ready;
  s_apk_taken = false;
  // A later start finds it and installs it when that one closes (not the APK: Android's
  // installer is asked now).
  if (platform != Platform::Quest)
    File::WriteStringToFile(ReadyPath(), fmt::format("{}\n{}\n", tag, ready));
  INFO_LOG_FMT(CORE, "Update: {} ready", tag);
}

// An update an earlier run made ready, when it is still newer; else what it left is removed.
void RestoreLocked()
{
  std::string text;
  if (GetPlatform() == Platform::Quest || !File::ReadFileToString(ReadyPath(), text))
  {
    ClearStage();
    return;
  }
  const std::vector<std::string> lines = SplitString(text, '\n');
  const std::string tag = lines.size() > 1 ? lines[0] : "";
  const std::string path = lines.size() > 1 ? lines[1] : "";
  const bool whole = GetPlatform() == Platform::Frame ? IsWholeRelease(path, BareVersion(tag)) :
                                                        File::Exists(path);
  if (GetMethodLocked() == Method::Install && IsNewer(CURRENT, tag) && whole &&
      s_machine.Restore(tag))
  {
    s_ready_path = path;
    INFO_LOG_FMT(CORE, "Update: {} is ready from the last run", tag);
    return;
  }
  if (GetPlatform() == Platform::LinuxPc && path.ends_with("/.botovr-update.AppImage"))
    File::Delete(path, File::IfAbsentBehavior::NoConsoleWarning);
  ClearStage();
}

// Host thread. Waits for the worker that ran last (it has ended, or is ending).
void JoinWorker()
{
  std::lock_guard lock(s_worker_mutex);
  if (s_worker.joinable())
    s_worker.join();
}

void StartWorker(std::function<void()> work)
{
  std::lock_guard lock(s_worker_mutex);
  if (s_worker.joinable())
    s_worker.join();
  s_worker = std::thread(std::move(work));
}

#ifdef SELF_UPDATE_POSIX
// The Frame's helper, as the program closes: apply.sh PID STAGE LOG MARK.
constexpr std::string_view APPLY_SCRIPT = R"SH(#!/bin/sh
# Boto VR's update on the Steam Frame, started by Boto VR as it closes:
#   apply.sh PID STAGE LOG MARK
# Waits (a minute at most) for Boto VR (PID) to be gone, then runs the new release's own install.sh
# from STAGE/release with the Steam library left alone. MARK says an install runs (the launcher waits
# for it). On success STAGE goes; else it stays, and the next time Boto VR closes it tries again.
unset LD_LIBRARY_PATH QT_PLUGIN_PATH QT_QPA_PLATFORM_PLUGIN_PATH QML_IMPORT_PATH QML2_IMPORT_PATH
pid=$1 stage=$2 log=$3 mark=$4
echo $$ > "$mark"
mkdir -p "$(dirname "$log")"
rc=1
i=0
while [ "$i" -lt 300 ] && kill -0 "$pid" 2> /dev/null; do
  sleep 0.2
  i=$((i + 1))
done
{
  echo "$(date '+%F %T') update from $stage"
  if kill -0 "$pid" 2> /dev/null; then
    echo "Boto VR did not close; the update waits for the next time it closes."
    rc=1
  else
    BOTOVR_VR_SKIP_STEAM=1 bash "$stage/release/install.sh"
    rc=$?
    echo "install.sh: $rc"
  fi
} >> "$log" 2>&1
if [ "$rc" -eq 0 ]; then
  rm -rf "$stage"
  rm -f "$(dirname "$mark")/ready.txt"
fi
rm -f "$mark"
exit "$rc"
)SH";
#endif

void ApplyAtExit()
{
#ifdef SELF_UPDATE_POSIX
  const Platform platform = GetPlatform();
  if (platform == Platform::LinuxPc)
  {
    const char* appimage = AppImagePath();
    if (!appimage)
      return;
    // The running program keeps its own copy open: the file can go now.
    if (rename(s_ready_path.c_str(), appimage) == 0)
    {
      NOTICE_LOG_FMT(CORE, "Update: {} replaced", appimage);
      File::Delete(ReadyPath(), File::IfAbsentBehavior::NoConsoleWarning);
    }
    else
    {
      ERROR_LOG_FMT(CORE, "Update: {} could not be replaced ({})", appimage, errno);
    }
    return;
  }
  if (platform != Platform::Frame)
    return;
  const std::string script = UpdateDir() + "apply.sh";
  if (!File::WriteStringToFile(script, APPLY_SCRIPT))
    return;
  const std::string stage = s_ready_path.substr(0, s_ready_path.rfind("release"));
  const std::string pid = std::to_string(getpid());
  const std::string log = File::GetUserPath(D_LOGS_IDX) + "boto-vr-update.log";
  const std::string mark = UpdateDir() + "installing";
  std::vector<std::string> args{"/bin/sh", script, pid, stage, log, mark};
  // Out of Boto VR's own scope, so Steam's end of the game does not end the install (Azahar VR).
  std::vector<std::string> scoped{"systemd-run", "--user", "--scope", "--quiet", "--collect",
                                  "--unit=botovr-update-" + pid, "--"};
  scoped.insert(scoped.end(), args.begin(), args.end());
  // systemd-run becomes the helper once the scope is made; when it ends at once, it could not.
  bool started = false;
  if (const pid_t scoped_pid = Spawn(scoped, true); scoped_pid > 0)
  {
    started = true;
    for (int i = 0; i < 10 && started; ++i)
    {
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
      int status = 0;
      started = waitpid(scoped_pid, &status, WNOHANG) == 0;
    }
  }
  if (!started && Spawn(args, true) < 0)
  {
    ERROR_LOG_FMT(CORE, "Update: the install could not be started");
    return;
  }
  NOTICE_LOG_FMT(CORE, "Update: installs from {} once Boto VR is gone", stage);
#endif
}
}  // namespace

bool View::Shown() const
{
  switch (phase)
  {
  case Phase::Available:
  case Phase::Downloading:
  case Phase::Verifying:
  case Phase::Extracting:
  case Phase::Ready:
  case Phase::Installing:
    return !version.empty();
  default:
    return false;
  }
}

bool IsAvailable()
{
  if (!PackageFor(GetPlatform(), false))
    return false;
#ifdef BOTOVR_UPDATE_CHECKS
  return true;
#else
  return TestUrl().has_value();
#endif
}

Method GetMethod()
{
  std::lock_guard lock(s_mutex);
  return GetMethodLocked();
}

void Check(std::function<void()> done)
{
  if (!IsAvailable())
    return;
  Method method;
  {
    std::lock_guard lock(s_mutex);
    if (s_started)
      return;
    s_started = true;
    File::CreateFullPath(UpdateDir());
    method = GetMethodLocked();
    RestoreLocked();
    const bool ready = s_machine.Get().phase == Phase::Ready;
    if (ready || !Config::Get(Config::MAIN_CHECK_FOR_UPDATES) || !s_machine.BeginCheck())
    {
      if (ready && done)
        done();
      return;
    }
  }
  StartWorker([method, done = std::move(done)] {
    const s64 now = static_cast<s64>(std::time(nullptr));
    std::string text;
    std::optional<CheckRecord> last;
    if (File::ReadFileToString(RecordPath(), text))
      last = ParseCheckRecord(text);
    std::optional<std::string> tag;
    u64 size = 0;
    if (!IsCheckDue(last, now))
    {
      tag = last->tag;
    }
    else if (const std::optional<Latest> latest = FetchLatest(method))
    {
      tag = latest->tag;
      size = latest->size;
      File::WriteStringToFile(RecordPath(), WriteCheckRecord({now, *tag}));
    }
    {
      std::lock_guard lock(s_mutex);
      // The record's tag may be this version now.
      s_machine.EndCheck(tag && IsNewer(CURRENT, *tag) ? tag : std::nullopt);
      s_asset_size = size;
      if (s_machine.Get().phase == Phase::Available)
        INFO_LOG_FMT(CORE, "Update check: {} is out", s_machine.Get().tag);
    }
    if (done)
      done();
  });
}

Pressed Press()
{
  std::string tag;
  u64 size = 0;
  Method method;
  {
    std::lock_guard lock(s_mutex);
    const State& state = s_machine.Get();
    switch (state.phase)
    {
    case Phase::Downloading:
    case Phase::Verifying:
    case Phase::Extracting:
      s_cancel = true;
      return Pressed::Cancelled;
    case Phase::Available:
      break;
    default:
      return Pressed::Nothing;
    }
    method = GetMethodLocked();
    if (method == Method::OpenPage)
      return Pressed::OpenPage;
    if (method == Method::Manual)
      return Pressed::Manual;
    if (!GetPackage())
      return Pressed::Nothing;
    tag = state.tag;
    size = s_asset_size;
    s_cancel = false;
    s_machine.Start();
  }
  const std::string asset = AssetName(tag, *GetPackage());
  StartWorker([tag, asset, size, method] { RunUpdate(tag, asset, size, method); });
  return Pressed::Started;
}

View GetView()
{
  std::lock_guard lock(s_mutex);
  const State& state = s_machine.Get();
  View view;
  view.phase = state.phase;
  view.version = BareVersion(state.tag);
  view.percent = state.percent;
  view.method = GetMethodLocked();
  view.home_only = GetPlatform() == Platform::Quest;
  view.failure = state.failure;
  view.failures = state.failures;
  return view;
}

std::string_view GetCurrentVersion()
{
  return CURRENT;
}

std::string GetReleasePage()
{
  std::lock_guard lock(s_mutex);
  return ReleasePageUrl(s_machine.Get().tag);
}

std::string TakeApk()
{
  std::lock_guard lock(s_mutex);
  if (GetPlatform() != Platform::Quest || s_apk_taken || !s_machine.HandOver())
    return {};
  s_apk_taken = true;
  return s_ready_path;
}

void InstallFailed()
{
  std::lock_guard lock(s_mutex);
  if (s_machine.Fail(Failure::NotInstalled))
  {
    File::Delete(s_ready_path, File::IfAbsentBehavior::NoConsoleWarning);
    s_apk_taken = false;
    s_ready_path.clear();
  }
}

void Shutdown()
{
  s_stop = true;
  JoinWorker();
  std::lock_guard lock(s_mutex);
  if (s_machine.Get().phase == Phase::Ready && GetMethodLocked() == Method::Install)
    ApplyAtExit();
}
}  // namespace SelfUpdate
