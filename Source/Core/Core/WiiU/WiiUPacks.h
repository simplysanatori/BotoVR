// Copyright 2026 Boto VR contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "Common/CommonTypes.h"
#include "Core/GameMods/GameMods.h"

// Cemu's graphic packs as the mods of a Wii U game. Cemu reads them and keeps the player's choices.
namespace WiiU
{
// The game's ID for GameMods. Its ID in the game list does not say which title it is.
std::string GetModsID(u64 title_id);
std::optional<u64> ParseModsID(std::string_view id);

// Where Cemu looks for them. The download has a folder of its own there, as in Cemu.
std::string GetGraphicPacksDir();
std::string GetDownloadedPacksDir();

// Empty where there is no Wii U part. Any thread.
std::vector<GameMods::Item> GetGraphicPacks(u64 title_id);
// For the title's next start.
GameMods::Result SetGraphicPack(u64 title_id, const std::string& id, bool enabled);
GameMods::Result SetGraphicPackChoice(u64 title_id, const std::string& id,
                                      const std::string& choice, const std::string& option);
}  // namespace WiiU
