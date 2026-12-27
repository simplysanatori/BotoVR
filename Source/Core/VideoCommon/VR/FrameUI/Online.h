// Copyright 2026 Boto VR contributors
// SPDX-License-Identifier: GPL-2.0-or-later

// The Online section's accounts: what is signed in, and the page that a name, a password or a key is
// typed on. No OpenXR here (unit tested).

#pragma once

#include <array>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "Common/CommonTypes.h"

namespace VR::UI
{
enum class TextPurpose
{
  None,
  AchievementsUser,
  AchievementsPassword,
  SteamGridDbKey,
  RomMServer,
  RomMSearch,
};

// Keys that are not letters.
constexpr char KEY_BACKSPACE = '\b';
constexpr char KEY_DONE = '\n';
constexpr char KEY_SHIFT = '\x01';
constexpr char KEY_SYMBOLS = '\x02';

constexpr std::size_t MAX_TEXT_ENTRY = 128;

struct TextEntry
{
  TextPurpose purpose = TextPurpose::None;
  std::string text;
  std::string user;  // of the password
  bool shift = false;
  bool symbols = false;
  bool show = false;  // a password or key as it is typed

  // Everything but KEY_DONE.
  void Type(char key);
  // Printable ASCII of it, without what is around it.
  void Paste(std::string_view pasted);
  // Takes the text out: nothing of a password stays here.
  std::string Take();

  bool IsSecret() const;
  std::string GetTitle() const;
  // What the field shows: a dot for each letter of a secret.
  std::string GetShown() const;

  bool operator==(const TextEntry&) const = default;
};

// The keyboard's rows, ten keys wide; a space is the Space key, '\0' no key.
constexpr int TEXT_KEY_ROWS = 4;
std::string_view GetTextKeys(const TextEntry& entry, int row);

// A game of the player's RomM server.
struct RomMGame
{
  enum class State
  {
    Ready,
    Present,    // in the games folder
    Unplayable,  // a zip, or several files
  };
  std::string name;
  u64 size = 0;  // 0: not known
  State state = State::Ready;

  bool operator==(const RomMGame&) const = default;
};

constexpr int ROMM_PER_PAGE = 6;

struct RomMConsoleInfo
{
  const char* name;
  std::string_view slug;  // RomM's
};
constexpr auto ROMM_CONSOLES = std::to_array<RomMConsoleInfo>({
    {"GameCube", "ngc"},
    {"Wii", "wii"},
#ifndef _WIN32  // which has no N64 library yet
    {"N64", "n64"},
#endif
#if !defined(_WIN32) && !defined(__ANDROID__)  // which have no Wii U library yet
    {"Wii U", "wiiu"},
#endif
});

struct RomMView
{
  std::string server;  // its host's name; empty: none
  bool signed_in = false;
  bool connecting = false;
  // Waits for the player to allow it on the server's page: the code, and where to type it.
  std::string code;
  std::string code_address;

  // The page of games.
  int console = 0;  // in ROMM_CONSOLES
  std::string search;
  int page = 0;
  int total = 0;
  bool loading = false;
  std::string failure;
  std::vector<RomMGame> games;

  int downloading = -1;  // in games, or -1
  bool is_downloading = false;  // also a game of another page
  int percent = 0;

  bool operator==(const RomMView&) const = default;
};

// Host thread; each returns at once (UICommon/RomMSession).
struct RomMHost
{
  std::function<void(const std::string& address)> set_server;  // and signs in; empty: forgets it
  std::function<void()> sign_in;  // or stops waiting for it
  std::function<void()> sign_out;
  std::function<void(int console, int page, const std::string& search)> browse;
  std::function<void(int index)> download;
  std::function<void()> cancel_download;
  std::function<RomMView()> get_view;  // any thread
};

// Once, at start.
void SetRomMHost(RomMHost host);
// Null: none.
const RomMHost* GetRomMHost();

// Writes a file that only the player can read, where there are such rights.
bool WritePrivateFile(const std::string& path, std::string_view text);

struct OnlineView
{
  bool has_achievements = false;  // in this build
  bool signing_in = false;
  std::string achievements_user;  // empty: signed out
  std::array<int, 2> unlock_sounds{};  // GameCube, Wii: UnlockSound
  bool has_steamgriddb_key = false;
  int thumbnails_percent = -1;  // -1: no download is on its way
  bool has_romm = false;  // in this build
  RomMView romm;

  bool operator==(const OnlineView&) const = default;
};

// Any thread.
OnlineView GetOnlineView();

// Host thread. Says what came of it in a message.
void SignInToAchievements(const std::string& user, const std::string& password);
void SignOutOfAchievements();

// The player's own SteamGridDB key: a file of its own, so that it is in no settings file that gets
// shared. Never logged.
std::string GetSteamGridDbKey();
bool SetSteamGridDbKey(std::string_view key);
}  // namespace VR::UI
