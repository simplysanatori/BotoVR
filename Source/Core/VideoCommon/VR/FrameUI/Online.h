// Copyright 2026 Boto VR contributors
// SPDX-License-Identifier: GPL-2.0-or-later

// The Online section's accounts: what is signed in, and the page that a name, a password or a key is
// typed on. No OpenXR here (unit tested).

#pragma once

#include <string>
#include <string_view>

#include "Common/CommonTypes.h"

namespace VR::UI
{
enum class TextPurpose
{
  None,
  AchievementsUser,
  AchievementsPassword,
  SteamGridDbKey,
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

struct OnlineView
{
  bool has_achievements = false;  // in this build
  bool signing_in = false;
  std::string achievements_user;  // empty: signed out
  bool has_steamgriddb_key = false;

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
