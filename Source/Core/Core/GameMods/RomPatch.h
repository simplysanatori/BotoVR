// Copyright 2026 Boto VR contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <optional>
#include <span>
#include <string>
#include <vector>

#include "Common/CommonTypes.h"

// Mods of N64 games that are patches of the ROM. The player's file stays as it is: the game is
// patched in memory each time it starts.
namespace GameMods
{
// The file that an xdelta (VCDIFF, RFC 3284) patch makes of `source`. Nothing when the patch is
// damaged, for another source, or compressed in a way this cannot read.
std::optional<std::vector<u8>> ApplyXdelta(std::span<const u8> source, std::span<const u8> patch);

struct RomPatchResult
{
  std::string name;   // the mod that is on, or empty: the ROM is as it was
  std::string error;  // why it could not be used, one sentence for the player. The ROM is as it was
};
// Puts the mod that is switched on for the game into `rom`, in any of the three byte orders.
// `id`: the mod to put in whether it is on or not, or none when it is empty.
RomPatchResult ApplyRomPatch(const std::string& game_id, std::vector<u8>* rom,
                             const std::optional<std::string>& id = {});
// The mod in the game that ApplyRomPatch was last used for, or empty. The player may have switched
// others on since: they are for the next start.
std::string GetRomPatchInUse();
}  // namespace GameMods
