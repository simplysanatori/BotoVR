// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "Common/CommonTypes.h"

namespace DiscIO
{
enum class Region;
}

namespace WiiU
{
// The systems that libboto-wiiu is built for so far.
#if defined(__linux__) && !defined(ANDROID)
constexpr bool IS_SUPPORTED = true;
#elif defined(_WIN32)
constexpr bool IS_SUPPORTED = true;
#else
constexpr bool IS_SUPPORTED = false;
#endif

constexpr u32 ICON_SIZE = 128;  // pixels each way

// What a .wua says about its game.
struct GameInfo
{
  u64 title_id = 0;
  u32 version = 0;  // with the update that is in the file
  DiscIO::Region region{};
  std::string product_code;  // the four characters of WUP-P-ARDE
  std::string maker_id;      // two characters
  std::string name;
  std::string publisher;
  std::vector<u32> icon;  // ICON_SIZE each way in RGBA, or empty

  // Never the ID of a disc: some of these four characters are a Wii game's too.
  std::string GetGameID() const { return "WUP-" + product_code; }
  std::string GetGameTDBID() const { return product_code + maker_id; }
};

bool IsWiiUExtension(std::string_view extension);

// Any thread. Nothing when it is no Wii U game, or this copy of Boto has no Wii U part.
std::optional<GameInfo> ReadGameInfo(const std::string& path);
// Why this copy has none, for the player, or empty.
std::string GetLibraryError();
}  // namespace WiiU
