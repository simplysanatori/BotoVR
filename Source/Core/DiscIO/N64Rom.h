// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "Common/CommonTypes.h"

#include "DiscIO/Enums.h"

// What an N64 cartridge's header says. A dump is in one of three byte orders, and the extension is
// often wrong about which: the first four bytes tell.
namespace DiscIO
{
constexpr size_t N64_HEADER_SIZE = 0x40;

enum class N64ByteOrder
{
  BigEndian,     // .z64, as the console reads it
  ByteSwapped,   // .v64, each two bytes swapped
  LittleEndian,  // .n64, each four bytes reversed
};

struct N64Rom
{
  N64ByteOrder byte_order = N64ByteOrder::BigEndian;
  std::string name;       // the header's, UTF-8, often cut short or in capitals
  std::string game_code;  // four characters such as NSME, or empty: homebrew often has none
  Country country = Country::Unknown;
  Region region = Region::Unknown;
  u8 revision = 0;
  u32 crc1 = 0;
  u32 crc2 = 0;
  u64 size = 0;
};

// .z64, .n64 or .v64, any case, with the dot. Not .bin, which is a GameCube disc's here.
bool IsN64Extension(std::string_view extension);

// From a file's first N64_HEADER_SIZE bytes and its size.
std::optional<N64Rom> ParseN64Header(std::span<const u8> header, u64 file_size);
std::optional<N64Rom> ReadN64Rom(const std::string& path);

// The game ID Boto goes by, for its settings and the time played: the game code, or one made of the
// file's name.
std::string GetN64GameID(const N64Rom& rom, std::string_view file_name);
// What the games list calls it: the file's name without the extension and the tags after it, as in
// "Super Mario 64 (USA) (Rev 1).z64". The header's name if nothing is left.
std::string GetN64Title(const N64Rom& rom, std::string_view file_name);
}  // namespace DiscIO
