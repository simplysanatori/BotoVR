// Copyright 2026 Boto VR contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "Common/CommonTypes.h"
#include "Core/ActionReplay.h"

// The GameShark codes that are known for an N64 game: those that come with Boto VR (mupen64plus'
// cheats and the list of N64 mods), and Project64's or libretro's, which are a download. The files
// are Data/Sys/GameMods/n64-*, which Tools/make-n64-codes.py writes. The player's own codes and
// what is switched on are GameShark.h's.
namespace GameMods
{
// An N64 game for the mods and codes: its ID and its header's checksums, "NSME-635A2BFF8B022326".
// Its revisions and its hacks have the same ID, and other addresses.
std::string GetN64ModsID(std::string_view game_id, u32 crc1, u32 crc2);
// The game ID in it, or nothing for any other game's ID.
std::optional<std::string> ParseN64ModsID(std::string_view id);

struct N64Code
{
  ActionReplay::ARCode code;  // off; no two of a game have the same name
  std::string group;          // "Player 1", whose name is "Player 1: Infinite Health"; or empty
  std::string author;
  std::string notes;
  bool cheat = true;  // not a fix, widescreen and so on
};

// Of this exact version of the game, in a fixed order: a download only adds some at the end.
std::vector<N64Code> GetN64Codes(const std::string& mods_id);

// The shape of the picture that a code of this name is for (16:9, 21:9), or 0.
float GetN64CodeAspect(std::string_view name);

namespace Internal
{
// What the lists have, one format each. The IDs are GetN64ModsID's.
std::vector<N64Code> ParseMupen64PlusCheats(std::string_view text, std::string_view mods_id);
std::vector<N64Code> ParseProject64Codes(std::string_view text);
std::vector<N64Code> ParseLibretroCheats(std::string_view text);

// A file that can be downloaded for a game.
struct N64CodeFile
{
  std::string source;  // "Project64", "libretro"
  bool cheats = false;
  std::string about;  // "Widescreen, Sixty Frames", "13 cheats"
  std::string sha256;
  std::string url;
  std::string path;  // where it is, or goes

  bool operator==(const N64CodeFile&) const = default;
};
std::vector<N64CodeFile> ParseN64CodeFiles(std::string_view index, std::string_view mods_id);
// Those that are not here yet.
std::vector<N64CodeFile> GetMissingN64CodeFiles(const std::string& mods_id);
}  // namespace Internal
}  // namespace GameMods
