// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <optional>
#include <span>
#include <string>
#include <vector>

#include "Common/CommonTypes.h"
#include "Core/ActionReplay.h"

namespace Common
{
class IniFile;
}

// The player's cheats for an N64 game: GameShark codes, which are Action Replay's for the N64, of
// lines with 8 and 4 hex digits. They are kept and switched on as a GameCube game's AR codes are,
// and libboto-n64 applies them.
//
// A value of ???? is one that the player picks. One such line has the list of them, as in
// mupen64plus' files: 8113D058 ???? 0001:"One",0002:"Two". Any others get the same value.
namespace GameShark
{
// Fills in the lines and choices of `code`. An empty line is nothing. The index of the first line
// that is not a valid code, or nothing when all are.
std::optional<size_t> ParseLines(std::span<const std::string> lines, ActionReplay::ARCode* code);
std::string SerializeLine(const ActionReplay::ARCode& code, size_t line);

// The one that is chosen, as an index into `choices`; 0 if there is none.
size_t GetChoice(const ActionReplay::ARCode& code);
void SetChoice(ActionReplay::ARCode* code, size_t choice);

// `listed`: those that are known for the game (GameMods/N64Codes.h). They are after the player's
// own, one of which takes the place of a listed one of its name.
std::vector<ActionReplay::ARCode> LoadCodes(const Common::IniFile& global_ini,
                                            const Common::IniFile& local_ini,
                                            std::vector<ActionReplay::ARCode> listed = {});
void SaveCodes(Common::IniFile* local_ini, std::span<const ActionReplay::ARCode> codes);

// The same with the game's own files, and with the listed codes when it is
// GameMods::GetN64ModsID's: just the game ID has none.
std::vector<ActionReplay::ARCode> LoadGameCodes(const std::string& mods_id, u16 revision);
bool SaveGameCodes(const std::string& mods_id, std::span<const ActionReplay::ARCode> codes);
}  // namespace GameShark
