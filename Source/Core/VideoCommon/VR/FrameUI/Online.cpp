// Copyright 2026 Boto VR contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "VideoCommon/VR/FrameUI/GamesHost.h"
#include "VideoCommon/VR/FrameUI/Online.h"
#include "VideoCommon/VR/FrameUI/UnlockSounds.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <filesystem>
#include <mutex>
#include <optional>
#include <system_error>

#include <fmt/format.h>

#include "Common/FileUtil.h"
#include "Common/HookableEvent.h"
#include "Common/StringUtil.h"

#include "Core/AchievementManager.h"
#include "Core/Config/AchievementSettings.h"
#include "Core/Core.h"
#include "Core/System.h"

#include "VideoCommon/VR/FrameUI/VrUi.h"

#ifdef USE_RETRO_ACHIEVEMENTS
#include <rcheevos/include/rc_error.h>
#endif

namespace VR::UI
{
namespace
{
constexpr const char* KEY_FILE = "SteamGridDB.key";

std::mutex s_key_mutex;
std::optional<std::string> s_key;
std::atomic<bool> s_signing_in = false;
RomMHost s_romm;

std::string GetKeyPath()
{
  return File::GetUserPath(D_CONFIG_IDX) + KEY_FILE;
}

bool IsTyped(char c)
{
  return c >= ' ' && c <= '~';
}
}  // namespace

void TextEntry::Type(char key)
{
  if (key == KEY_BACKSPACE)
  {
    if (!text.empty())
      text.pop_back();
  }
  else if (key == KEY_SHIFT)
  {
    shift = !shift;
  }
  else if (key == KEY_SYMBOLS)
  {
    symbols = !symbols;
    shift = false;
  }
  else if (IsTyped(key) && text.size() < MAX_TEXT_ENTRY)
  {
    text += key;
    // For one letter, as a phone's.
    shift = false;
  }
}

void TextEntry::Paste(std::string_view pasted)
{
  text.clear();
  for (const char c : StripWhitespace(pasted))
  {
    if (IsTyped(c) && text.size() < MAX_TEXT_ENTRY)
      text += c;
  }
}

std::string TextEntry::Take()
{
  std::string taken = text;
  std::ranges::fill(text, '\0');
  *this = {};
  return taken;
}

bool TextEntry::IsSecret() const
{
  return purpose == TextPurpose::AchievementsPassword || purpose == TextPurpose::SteamGridDbKey;
}

std::string TextEntry::GetTitle() const
{
  switch (purpose)
  {
  case TextPurpose::AchievementsUser:
    return "RetroAchievements Username";
  case TextPurpose::AchievementsPassword:
    return "RetroAchievements Password";
  case TextPurpose::SteamGridDbKey:
    return "SteamGridDB Key";
  case TextPurpose::RomMServer:
    return "RomM Server Address";
  case TextPurpose::RomMSearch:
    return "Search RomM";
  case TextPurpose::None:
    break;
  }
  return {};
}

std::string TextEntry::GetShown() const
{
  if (!IsSecret() || show)
    return text;
  std::string dots;
  for (std::size_t i = 0; i < text.size(); ++i)
    dots += "•";
  return dots;
}

std::string_view GetTextKeys(const TextEntry& entry, int row)
{
  using Rows = std::array<std::string_view, TEXT_KEY_ROWS>;
  using namespace std::string_view_literals;
  static constexpr Rows LOWER{"1234567890"sv, "qwertyuiop"sv, "asdfghjkl\b"sv,
                              "\x01zxcvbnm\x02\n"sv};
  static constexpr Rows UPPER{"1234567890"sv, "QWERTYUIOP"sv, "ASDFGHJKL\b"sv,
                              "\x01ZXCVBNM\x02\n"sv};
  // All the rest of ASCII.
  static constexpr Rows SYMBOLS{"!@#$%^&*()"sv, "-_=+[]{}\\|"sv, "`~;:'\",.<\b"sv,
                                ">/? \0\0\0\0\x02\n"sv};
  if (row < 0 || row >= TEXT_KEY_ROWS)
    return {};
  const Rows& rows = entry.symbols ? SYMBOLS : entry.shift ? UPPER : LOWER;
  return rows[static_cast<std::size_t>(row)];
}

void SetRomMHost(RomMHost host)
{
  s_romm = std::move(host);
}

const RomMHost* GetRomMHost()
{
  return s_romm.get_view ? &s_romm : nullptr;
}

bool WritePrivateFile(const std::string& path, std::string_view text)
{
  // The rights first, then what is secret.
  if (!File::WriteStringToFile(path, {}))
    return false;
  std::error_code error;
  std::filesystem::permissions(StringToPath(path),
                               std::filesystem::perms::owner_read |
                                   std::filesystem::perms::owner_write,
                               error);
  return File::WriteStringToFile(path, text);
}

OnlineView GetOnlineView()
{
  OnlineView view;
#ifdef USE_RETRO_ACHIEVEMENTS
  view.has_achievements = true;
  view.unlock_sounds = GetChosenUnlockSounds();
  view.signing_in = s_signing_in;
  if (!Config::Get(Config::RA_API_TOKEN).empty())
    view.achievements_user = Config::Get(Config::RA_USERNAME);
#endif
  view.has_steamgriddb_key = !GetSteamGridDbKey().empty();
  view.thumbnails_percent = GetThumbnailsDownload().percent;
  if (const RomMHost* const romm = GetRomMHost())
  {
    view.has_romm = true;
    view.romm = romm->get_view();
  }
  return view;
}

void SignInToAchievements(const std::string& user, const std::string& password)
{
#ifdef USE_RETRO_ACHIEVEMENTS
  if (user.empty() || password.empty() || s_signing_in.exchange(true))
    return;
  auto& achievements = AchievementManager::GetInstance();
  // For the rest of the process: it answers only while a sign-in from here is on its way.
  static const Common::EventHook hook = achievements.login_event.Register([](int result) {
    if (!s_signing_in.exchange(false))
      return;
    if (result != RC_OK)
    {
      VrUi::PostAnswer(result == RC_INVALID_CREDENTIALS ? "Wrong Username or Password" :
                                                         "Could Not Sign In to RetroAchievements");
      return;
    }
    // A game that already runs was not looked up.
    VrUi::PostAnswer(Core::IsUninitialized(Core::System::GetInstance()) ?
                         "Signed In to RetroAchievements" :
                         "Signed In: Achievements Start with the Next Game");
  });
  Config::SetBaseOrCurrent(Config::RA_ENABLED, true);
  // The old account's token would sign in by itself.
  Config::SetBaseOrCurrent(Config::RA_API_TOKEN, std::string());
  Config::SetBaseOrCurrent(Config::RA_USERNAME, user);
  achievements.Init(nullptr);
  achievements.Login(password);
#endif
}

void SignOutOfAchievements()
{
#ifdef USE_RETRO_ACHIEVEMENTS
  AchievementManager::GetInstance().Logout();
  VrUi::PostAnswer("Signed Out of RetroAchievements");
#endif
}

std::string GetSteamGridDbKey()
{
  std::lock_guard lock(s_key_mutex);
  if (!s_key)
  {
    std::string text;
    File::ReadFileToString(GetKeyPath(), text);
    s_key = std::string(StripWhitespace(text));
  }
  return *s_key;
}

bool SetSteamGridDbKey(std::string_view key)
{
  const std::string path = GetKeyPath();
  const std::string text(StripWhitespace(key));
  std::lock_guard lock(s_key_mutex);
  if (text.empty())
  {
    s_key.emplace();
    return File::Delete(path, File::IfAbsentBehavior::NoConsoleWarning);
  }
  if (!WritePrivateFile(path, text))
    return false;
  s_key = text;
  return true;
}
}  // namespace VR::UI
