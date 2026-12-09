// Copyright Azahar for Frame contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/SelfUpdate/Release.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdio>

#include <fmt/format.h>
#include <mbedtls/sha256.h>
#include <picojson.h>

#include "Common/IOFile.h"

namespace SelfUpdate
{
namespace
{
bool IsDigit(char c)
{
  return c >= '0' && c <= '9';
}

bool IsAlnum(char c)
{
  return IsDigit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

// A decimal number of up to 9 digits with no leading zero (except "0" itself); advances `s`.
std::optional<u32> Number(std::string_view& s)
{
  std::size_t n = 0;
  while (n < s.size() && IsDigit(s[n]))
    ++n;
  if (n == 0 || n > 9 || (n > 1 && s[0] == '0'))
    return std::nullopt;
  u32 value = 0;
  for (std::size_t i = 0; i < n; ++i)
    value = value * 10 + static_cast<u32>(s[i] - '0');
  s.remove_prefix(n);
  return value;
}

bool Eat(std::string_view& s, char c)
{
  if (s.empty() || s.front() != c)
    return false;
  s.remove_prefix(1);
  return true;
}

bool IsNumeric(std::string_view id)
{
  return !id.empty() && std::ranges::all_of(id, IsDigit);
}

// Dot-separated identifiers of [0-9A-Za-z-]; a numeric one has no leading zero.
std::optional<std::vector<std::string>> Identifiers(std::string_view s, bool numbers_checked)
{
  std::vector<std::string> ids;
  while (true)
  {
    const std::size_t dot = s.find('.');
    const std::string_view id = s.substr(0, dot);
    if (id.empty() || id.size() > 32 ||
        !std::ranges::all_of(id, [](char c) { return IsAlnum(c) || c == '-'; }))
    {
      return std::nullopt;
    }
    if (numbers_checked && IsNumeric(id) && id.size() > 1 && id[0] == '0')
      return std::nullopt;
    ids.emplace_back(id);
    if (dot == std::string_view::npos)
      return ids;
    s.remove_prefix(dot + 1);
  }
}

std::string_view Bare(std::string_view tag)
{
  if (!tag.empty() && tag.front() == 'v')
    tag.remove_prefix(1);
  return tag;
}
}  // namespace

std::optional<Version> ParseVersion(std::string_view s)
{
  if (s.size() > 96)
    return std::nullopt;
  Version v;
  Eat(s, 'v');
  const auto major = Number(s);
  if (!major || !Eat(s, '.'))
    return std::nullopt;
  const auto minor = Number(s);
  if (!minor || !Eat(s, '.'))
    return std::nullopt;
  const auto patch = Number(s);
  if (!patch)
    return std::nullopt;
  v.major = *major;
  v.minor = *minor;
  v.patch = *patch;
  const std::size_t plus = s.find('+');
  std::string_view build;
  if (plus != std::string_view::npos)
  {
    build = s.substr(plus + 1);
    s = s.substr(0, plus);
    if (!Identifiers(build, false))
      return std::nullopt;
  }
  if (s.empty())
    return v;
  if (!Eat(s, '-'))
    return std::nullopt;
  auto pre = Identifiers(s, true);
  if (!pre)
    return std::nullopt;
  v.pre = std::move(*pre);
  return v;
}

int Compare(const Version& a, const Version& b)
{
  if (a.major != b.major)
    return a.major < b.major ? -1 : 1;
  if (a.minor != b.minor)
    return a.minor < b.minor ? -1 : 1;
  if (a.patch != b.patch)
    return a.patch < b.patch ? -1 : 1;
  // A release is higher than its pre-releases.
  if (a.pre.empty() || b.pre.empty())
    return a.pre.empty() == b.pre.empty() ? 0 : (a.pre.empty() ? 1 : -1);
  for (std::size_t i = 0; i < std::min(a.pre.size(), b.pre.size()); ++i)
  {
    const std::string& x = a.pre[i];
    const std::string& y = b.pre[i];
    const bool xn = IsNumeric(x);
    const bool yn = IsNumeric(y);
    if (xn && yn)
    {
      // No leading zeros, so the longer one is the higher number.
      if (x.size() != y.size())
        return x.size() < y.size() ? -1 : 1;
      if (x != y)
        return x < y ? -1 : 1;
      continue;
    }
    // Numbers are lower than words.
    if (xn != yn)
      return xn ? -1 : 1;
    if (x != y)
      return x < y ? -1 : 1;
  }
  if (a.pre.size() != b.pre.size())
    return a.pre.size() < b.pre.size() ? -1 : 1;
  return 0;
}

bool IsNewer(std::string_view current, std::string_view tag)
{
  const auto now = ParseVersion(current);
  const auto next = ParseVersion(tag);
  return now && next && Compare(*next, *now) > 0;
}

std::string BareVersion(std::string_view tag)
{
  return ParseVersion(tag) ? std::string(Bare(tag)) : std::string{};
}

Platform CurrentPlatform()
{
#if defined(ANDROID) && defined(ENABLE_VR)
  return Platform::Quest;
#elif defined(ANDROID)
  // The 2D app (the standard flavour) is not Boto VR's.
  return Platform::Other;
#elif defined(_WIN32)
  return Platform::Windows;
#elif defined(__linux__) && defined(__aarch64__) && !defined(BOTOVR_PC)
  return Platform::Frame;
#elif defined(__linux__) && defined(__x86_64__)
  return Platform::LinuxPc;
#else
  return Platform::Other;
#endif
}

std::string AssetName(std::string_view tag, Package package)
{
  const std::string version = BareVersion(tag);
  if (version.empty())
    return {};
  switch (package)
  {
  case Package::FrameTarball:
    return fmt::format("botovr-{}-linux-arm64.tar.gz", version);
  case Package::Apk:
    return fmt::format("botovr-{}-quest.apk", version);
  case Package::WindowsZip:
    return fmt::format("botovr-{}-windows-x64.zip", version);
  case Package::AppImage:
    return fmt::format("botovr-{}-linux-x86_64.AppImage", version);
  case Package::LinuxTarball:
    return fmt::format("botovr-{}-linux-x86_64.tar.gz", version);
  }
  return {};
}

std::optional<Package> PackageFor(Platform platform, bool appimage)
{
  switch (platform)
  {
  case Platform::Frame:
    return Package::FrameTarball;
  case Platform::Quest:
    return Package::Apk;
  case Platform::Windows:
    return Package::WindowsZip;
  case Platform::LinuxPc:
    return appimage ? Package::AppImage : Package::LinuxTarball;
  case Platform::Other:
    break;
  }
  return std::nullopt;
}

const Release::Asset* Release::Find(std::string_view name) const
{
  const auto it = std::ranges::find(assets, name, &Asset::name);
  return it == assets.end() ? nullptr : &*it;
}

std::optional<Release> ParseRelease(std::string_view json)
{
  picojson::value value;
  const char* first = json.data();
  const std::string error = picojson::parse(value, first, json.data() + json.size());
  if (!error.empty() || !value.is<picojson::object>())
    return std::nullopt;
  const picojson::object& reply = value.get<picojson::object>();
  // A draft or a pre-release is never an update, and a reply that does not say is not trusted.
  for (const char* flag : {"draft", "prerelease"})
  {
    const auto it = reply.find(flag);
    if (it == reply.end() || !it->second.is<bool>() || it->second.get<bool>())
      return std::nullopt;
  }
  const auto tag = reply.find("tag_name");
  if (tag == reply.end() || !tag->second.is<std::string>() ||
      !ParseVersion(tag->second.get<std::string>()))
  {
    return std::nullopt;
  }
  Release release;
  release.tag = tag->second.get<std::string>();
  const auto assets = reply.find("assets");
  if (assets != reply.end() && assets->second.is<picojson::array>())
  {
    for (const picojson::value& item : assets->second.get<picojson::array>())
    {
      if (!item.is<picojson::object>())
        continue;
      const picojson::object& asset = item.get<picojson::object>();
      const auto name = asset.find("name");
      if (name == asset.end() || !name->second.is<std::string>() ||
          !IsSafeAssetName(name->second.get<std::string>()))
      {
        continue;
      }
      Release::Asset entry{name->second.get<std::string>()};
      const auto size = asset.find("size");
      if (size != asset.end() && size->second.is<double>() && size->second.get<double>() > 0.0 &&
          size->second.get<double>() < 1e15)
      {
        entry.size = static_cast<u64>(size->second.get<double>());
      }
      release.assets.push_back(std::move(entry));
    }
  }
  return release;
}

std::string ReleasePageUrl(std::string_view tag)
{
  // A tag that parses holds only letters, digits, dots, '-' and '+'.
  if (!ParseVersion(tag))
    return "https://github.com/simplysanatori/BotoVR/releases/latest";
  return fmt::format("https://github.com/simplysanatori/BotoVR/releases/tag/{}", tag);
}

bool IsReleasePageUrl(std::string_view url)
{
  constexpr std::string_view BASE = "https://github.com/simplysanatori/BotoVR/releases/";
  if (!url.starts_with(BASE))
    return false;
  url.remove_prefix(BASE.size());
  if (url == "latest")
    return true;
  constexpr std::string_view TAG = "tag/";
  return url.starts_with(TAG) && ParseVersion(url.substr(TAG.size())).has_value();
}

bool IsSafeAssetName(std::string_view name)
{
  if (name.empty() || name.size() > 160 || name.find("..") != std::string_view::npos ||
      name.front() == '.' || name.front() == '-')
  {
    return false;
  }
  return std::ranges::all_of(
      name, [](char c) { return IsAlnum(c) || c == '.' || c == '-' || c == '_' || c == '+'; });
}

std::string AssetUrl(std::string_view tag, std::string_view name, std::string_view base)
{
  if (!ParseVersion(tag) || !IsSafeAssetName(name))
    return {};
  return fmt::format("{}/{}/{}", base, tag, name);
}

bool IsGitHubUrl(std::string_view url)
{
  constexpr std::string_view SCHEME = "https://";
  if (!url.starts_with(SCHEME) || url.size() > 4096)
    return false;
  if (std::ranges::any_of(url, [](char c) {
        const auto u = static_cast<unsigned char>(c);
        return u <= 0x20 || u >= 0x7f || c == '\\' || c == '"' || c == '\'';
      }))
  {
    return false;
  }
  std::string_view host = url.substr(SCHEME.size());
  host = host.substr(0, host.find_first_of("/?#"));
  if (host.empty() || host.front() == '.' || host.back() == '.' ||
      !std::ranges::all_of(host, [](char c) { return IsAlnum(c) || c == '.' || c == '-'; }))
  {
    // Also no user ('@') and no port (':').
    return false;
  }
  std::string lower(host);
  std::ranges::transform(lower, lower.begin(), [](char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
  });
  constexpr std::string_view CDN = ".githubusercontent.com";
  return lower == "github.com" || lower == "api.github.com" ||
         (lower.size() > CDN.size() && lower.ends_with(CDN));
}

std::optional<std::string> ParseSha256Sums(std::string_view body, std::string_view name)
{
  if (!IsSafeAssetName(name))
    return std::nullopt;
  while (!body.empty())
  {
    const std::size_t nl = body.find('\n');
    std::string_view line = body.substr(0, nl);
    body.remove_prefix(nl == std::string_view::npos ? body.size() : nl + 1);
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t'))
      line.remove_suffix(1);
    if (line.size() < 66 || (line[64] != ' ' && line[64] != '\t'))
      continue;
    std::string hex;
    for (const char c : line.substr(0, 64))
    {
      if (IsDigit(c) || (c >= 'a' && c <= 'f'))
        hex.push_back(c);
      else if (c >= 'A' && c <= 'F')
        hex.push_back(static_cast<char>(c - 'A' + 'a'));
    }
    if (hex.size() != 64)
      continue;
    std::string_view file = line.substr(65);
    while (!file.empty() && (file.front() == ' ' || file.front() == '\t'))
      file.remove_prefix(1);
    if (!file.empty() && file.front() == '*')
      file.remove_prefix(1);
    if (file.starts_with("./"))
      file.remove_prefix(2);
    if (file == name)
      return hex;
  }
  return std::nullopt;
}

namespace
{
std::string ToHex(const std::array<u8, 32>& digest)
{
  std::string hex;
  hex.reserve(64);
  for (const u8 b : digest)
    hex += fmt::format("{:02x}", b);
  return hex;
}
}  // namespace

std::string Sha256Hex(std::span<const u8> data)
{
  std::array<u8, 32> digest{};
  mbedtls_sha256_ret(data.data(), data.size(), digest.data(), 0);
  return ToHex(digest);
}

std::optional<std::string> FileSha256Hex(const std::string& path)
{
  File::IOFile file(path, "rb");
  if (!file.IsOpen())
    return std::nullopt;
  mbedtls_sha256_context context;
  mbedtls_sha256_init(&context);
  mbedtls_sha256_starts_ret(&context, 0);
  std::vector<u8> buffer(1 << 20);
  u64 left = file.GetSize();
  bool ok = true;
  while (left > 0)
  {
    const std::size_t n = static_cast<std::size_t>(std::min<u64>(left, buffer.size()));
    if (!file.ReadBytes(buffer.data(), n))
    {
      ok = false;
      break;
    }
    mbedtls_sha256_update_ret(&context, buffer.data(), n);
    left -= n;
  }
  std::array<u8, 32> digest{};
  mbedtls_sha256_finish_ret(&context, digest.data());
  mbedtls_sha256_free(&context);
  if (!ok)
    return std::nullopt;
  return ToHex(digest);
}

std::string WriteCheckRecord(const CheckRecord& record)
{
  return fmt::format("checked {}\nnewer {}\n", record.time, record.tag);
}

std::optional<CheckRecord> ParseCheckRecord(std::string_view text)
{
  CheckRecord record;
  bool has_time = false;
  while (!text.empty())
  {
    const std::size_t nl = text.find('\n');
    std::string_view line = text.substr(0, nl);
    text.remove_prefix(nl == std::string_view::npos ? text.size() : nl + 1);
    if (line.starts_with("checked "))
    {
      line.remove_prefix(8);
      const auto [end, error] = std::from_chars(line.data(), line.data() + line.size(), record.time);
      has_time = error == std::errc{} && end == line.data() + line.size();
    }
    else if (line.starts_with("newer "))
    {
      line.remove_prefix(6);
      if (ParseVersion(line))
        record.tag = line;
    }
  }
  if (!has_time)
    return std::nullopt;
  return record;
}

bool IsCheckDue(const std::optional<CheckRecord>& last, s64 now)
{
  return !last || now < last->time || now - last->time >= CHECK_EVERY_S;
}

int PercentFor(Phase phase, int download_percent)
{
  switch (phase)
  {
  case Phase::Downloading:
    return std::clamp(download_percent, 0, 95);
  case Phase::Verifying:
    return 97;
  case Phase::Extracting:
    return 99;
  case Phase::Ready:
  case Phase::Installing:
    return 100;
  default:
    return 0;
  }
}

bool Machine::BeginCheck()
{
  if (m_state.phase != Phase::Idle)
    return false;
  m_state.phase = Phase::Checking;
  return true;
}

bool Machine::EndCheck(const std::optional<std::string>& newer_tag)
{
  if (m_state.phase != Phase::Checking)
    return false;
  if (newer_tag && ParseVersion(*newer_tag))
  {
    m_state.phase = Phase::Available;
    m_state.tag = *newer_tag;
  }
  else
  {
    m_state.phase = Phase::Current;
    m_state.tag.clear();
  }
  return true;
}

bool Machine::Start()
{
  if (m_state.phase != Phase::Available)
    return false;
  m_state.phase = Phase::Downloading;
  m_state.percent = 0;
  return true;
}

bool Machine::Progress(u64 done, u64 total)
{
  if (m_state.phase != Phase::Downloading)
    return false;
  if (total == 0)
    return true;
  const int percent = static_cast<int>(std::min<u64>(done, total) * 95 / total);
  m_state.percent = std::max(m_state.percent, percent);
  return true;
}

bool Machine::Downloaded()
{
  if (m_state.phase != Phase::Downloading)
    return false;
  m_state.phase = Phase::Verifying;
  m_state.percent = PercentFor(Phase::Verifying, 0);
  return true;
}

bool Machine::Verified(bool extract)
{
  if (m_state.phase != Phase::Verifying)
    return false;
  m_state.phase = extract ? Phase::Extracting : Phase::Ready;
  m_state.percent = PercentFor(m_state.phase, 0);
  return true;
}

bool Machine::Extracted()
{
  if (m_state.phase != Phase::Extracting)
    return false;
  m_state.phase = Phase::Ready;
  m_state.percent = 100;
  return true;
}

bool Machine::HandOver()
{
  if (m_state.phase != Phase::Ready)
    return false;
  m_state.phase = Phase::Installing;
  return true;
}

bool Machine::Fail(Failure failure)
{
  switch (m_state.phase)
  {
  case Phase::Downloading:
  case Phase::Verifying:
  case Phase::Extracting:
  case Phase::Ready:
  case Phase::Installing:
    break;
  default:
    return false;
  }
  m_state.phase = Phase::Available;
  m_state.percent = 0;
  m_state.failure = failure;
  ++m_state.failures;
  return true;
}

bool Machine::Cancel()
{
  switch (m_state.phase)
  {
  case Phase::Downloading:
  case Phase::Verifying:
  case Phase::Extracting:
    break;
  default:
    return false;
  }
  m_state.phase = Phase::Available;
  m_state.percent = 0;
  return true;
}

bool Machine::Restore(std::string tag)
{
  if (m_state.phase != Phase::Idle || !ParseVersion(tag))
    return false;
  m_state.phase = Phase::Ready;
  m_state.tag = std::move(tag);
  m_state.percent = 100;
  return true;
}
}  // namespace SelfUpdate
