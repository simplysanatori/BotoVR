// Copyright Azahar for Frame contributors
// SPDX-License-Identifier: GPL-2.0-or-later

// The update check's pure parts, from Azahar VR's update_version: versions, GitHub's "latest
// release" reply, the release's file names, SHA256SUMS, the addresses a download may use, the
// record of the last check, and the steps of an update. No network, no files (unit tested).

#pragma once

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "Common/CommonTypes.h"

namespace SelfUpdate
{
// Semantic versions: `[v]X.Y.Z`, with a pre-release after a '-' (0.2.0-beta.1) and build data after
// a '+', which does not count. Anything else does not parse, and what does not parse never alerts.
struct Version
{
  u32 major = 0;
  u32 minor = 0;
  u32 patch = 0;
  std::vector<std::string> pre;  // the pre-release's identifiers; none for a release
};

std::optional<Version> ParseVersion(std::string_view text);
// <0, 0, >0 as in semver: 0.1.0-beta.1 < 0.1.0-beta.2 < 0.1.0 < 0.1.1.
int Compare(const Version& a, const Version& b);
// True only when both parse and `tag` is higher than `current`.
bool IsNewer(std::string_view current, std::string_view tag);
// "0.1.1" for "v0.1.1"; "" when it does not parse.
std::string BareVersion(std::string_view tag);

// Where this build runs.
enum class Platform
{
  Frame,    // Steam Frame: Linux arm64, ~/botovr
  Quest,    // Meta Quest and VIVE XR Elite: the APK
  Windows,  // PC VR, the zip
  LinuxPc,  // PC VR, the AppImage or the tarball
  Other,
};
Platform CurrentPlatform();

// A release's files, as the README names them.
enum class Package
{
  FrameTarball,  // botovr-<ver>-linux-arm64.tar.gz
  Apk,           // botovr-<ver>-quest.apk
  WindowsZip,    // botovr-<ver>-windows-x64.zip
  AppImage,      // botovr-<ver>-linux-x86_64.AppImage
  LinuxTarball,  // botovr-<ver>-linux-x86_64.tar.gz
};
// "" for a tag that does not parse.
std::string AssetName(std::string_view tag, Package package);
// What a platform installs; `appimage`: the program runs from an AppImage. Nothing for Other.
std::optional<Package> PackageFor(Platform platform, bool appimage);

constexpr std::string_view SUMS_NAME = "SHA256SUMS";

// A published release (not a draft, not marked pre-release) whose tag parses.
struct Release
{
  struct Asset
  {
    std::string name;
    u64 size = 0;  // 0: not said
    bool operator==(const Asset&) const = default;
  };
  std::string tag;
  std::vector<Asset> assets;

  const Asset* Find(std::string_view name) const;
};
std::optional<Release> ParseRelease(std::string_view json);

// https://github.com/simplysanatori/BotoVR/releases/tag/<tag>, or .../releases/latest for a tag that
// does not parse.
std::string ReleasePageUrl(std::string_view tag);
// True only for a page ReleasePageUrl makes, with nothing else in it.
bool IsReleasePageUrl(std::string_view url);
// `base` + /<tag>/<name>; "" when the tag does not parse or the name has anything odd in it.
constexpr std::string_view DOWNLOAD_BASE = "https://github.com/simplysanatori/BotoVR/releases/download";
constexpr std::string_view API_URL = "https://api.github.com/repos/simplysanatori/BotoVR/releases/latest";
std::string AssetUrl(std::string_view tag, std::string_view name,
                     std::string_view base = DOWNLOAD_BASE);
bool IsSafeAssetName(std::string_view name);

// An https address on github.com or *.githubusercontent.com, with no user, port or odd character.
bool IsGitHubUrl(std::string_view url);

// The 64-character lowercase SHA-256 of `name` in a SHA256SUMS file (sha256sum's lines); nullopt if
// it is not there.
std::optional<std::string> ParseSha256Sums(std::string_view body, std::string_view name);
std::string Sha256Hex(std::span<const u8> data);
// Of a file, read in pieces; nullopt when it cannot be read.
std::optional<std::string> FileSha256Hex(const std::string& path);

// The last check: when (seconds since 1970) and the newer version it found for this platform ("":
// none). Written after every answer from GitHub, so a second start that day uses it.
struct CheckRecord
{
  s64 time = 0;
  std::string tag;
  bool operator==(const CheckRecord&) const = default;
};
constexpr s64 CHECK_EVERY_S = 24 * 60 * 60;
std::string WriteCheckRecord(const CheckRecord& record);
std::optional<CheckRecord> ParseCheckRecord(std::string_view text);
// A day after the last, or a clock that went back.
bool IsCheckDue(const std::optional<CheckRecord>& last, s64 now);

// The steps of an update. Downloading counts 0 to 95%, Verifying is 97%, Extracting 99%, Ready
// 100%; a failure or a cancel goes back to Available (Failure says which).
enum class Phase
{
  Idle,         // not checked (or the check is off)
  Checking,
  Current,      // no newer version
  Available,
  Downloading,
  Verifying,
  Extracting,
  Ready,        // waits for the program to close (Frame, AppImage) or for Android's installer
  Installing,   // handed to Android's installer
};

enum class Failure
{
  None,
  NotDownloaded,  // no connection, a refused address, too big, or the SHA-256 is not the release's
  NotInstalled,   // it could not be unpacked or installed
};

struct State
{
  Phase phase = Phase::Idle;
  std::string tag;  // of the newer version
  int percent = 0;
  Failure failure = Failure::None;  // the last one
  u32 failures = 0;                 // counts them
  bool operator==(const State&) const = default;
};

// Each step is only taken from the phase it follows; false: not now, and nothing changed.
class Machine
{
public:
  const State& Get() const { return m_state; }

  bool BeginCheck();                                 // Idle -> Checking
  bool EndCheck(const std::optional<std::string>& newer_tag);  // Checking -> Available or Current
  bool Start();                                      // Available -> Downloading at 0%
  bool Progress(u64 done, u64 total);                // Downloading: 0 to 95%, never back
  bool Downloaded();                                 // Downloading -> Verifying
  bool Verified(bool extract);                       // Verifying -> Extracting, or Ready
  bool Extracted();                                  // Extracting -> Ready
  bool HandOver();                                   // Ready -> Installing (Android)
  bool Fail(Failure failure);  // Downloading..Installing -> Available
  bool Cancel();               // Downloading..Extracting -> Available
  bool Restore(std::string tag);  // Idle -> Ready: an update made ready by an earlier run

private:
  State m_state;
};

int PercentFor(Phase phase, int download_percent);
}  // namespace SelfUpdate
