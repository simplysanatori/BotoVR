// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "DiscIO/N64Rom.h"

#include <algorithm>
#include <array>
#include <tuple>
#include <utility>

#include <fmt/format.h>

#include "Common/IOFile.h"
#include "Common/StringUtil.h"
#include "Common/Swap.h"

namespace DiscIO
{
namespace
{
// The header and the boot code after it. Nothing shorter can start.
constexpr u64 MIN_ROM_SIZE = 0x1000;
// The core counts a ROM's size in 32 bits.
constexpr u64 MAX_ROM_SIZE = 0xFFFFFFFF;

// Which bytes PAL games have is as in mupen64plus-core (rom_country_code_to_system_type).
std::pair<Country, Region> GetN64Country(u8 code)
{
  switch (code)
  {
  case 'J':
    return {Country::Japan, Region::NTSC_J};
  case 'E':
    return {Country::USA, Region::NTSC_U};
  case 'D':
    return {Country::Germany, Region::PAL};
  case 'F':
    return {Country::France, Region::PAL};
  case 'I':
    return {Country::Italy, Region::PAL};
  case 'S':
    return {Country::Spain, Region::PAL};
  case 'U':
    return {Country::Australia, Region::PAL};
  case 'P':
  case 'X':
  case 'Y':
    return {Country::Europe, Region::PAL};
  default:
    return {Country::Unknown, Region::Unknown};
  }
}

std::string_view WithoutExtension(std::string_view file_name)
{
  const size_t dot = file_name.rfind('.');
  return dot == std::string_view::npos || dot == 0 ? file_name : file_name.substr(0, dot);
}
}  // namespace

bool IsN64Extension(std::string_view extension)
{
  std::string lower(extension);
  Common::ToLower(&lower);
  return lower == ".z64" || lower == ".n64" || lower == ".v64";
}

std::optional<N64Rom> ParseN64Header(std::span<const u8> header, u64 file_size)
{
  if (header.size() < N64_HEADER_SIZE || file_size < MIN_ROM_SIZE || file_size > MAX_ROM_SIZE)
    return std::nullopt;

  std::array<u8, N64_HEADER_SIZE> data;
  std::copy_n(header.begin(), data.size(), data.begin());

  // The same check as the core's (is_valid_rom), so that the list has nothing that cannot start.
  N64Rom rom;
  switch (Common::swap32(data.data()))
  {
  case 0x80371240:
    rom.byte_order = N64ByteOrder::BigEndian;
    break;
  case 0x37804012:
    if (file_size % 2 != 0)
      return std::nullopt;
    rom.byte_order = N64ByteOrder::ByteSwapped;
    for (size_t i = 0; i < data.size(); i += 2)
      std::swap(data[i], data[i + 1]);
    break;
  case 0x40123780:
    if (file_size % 4 != 0)
      return std::nullopt;
    rom.byte_order = N64ByteOrder::LittleEndian;
    for (size_t i = 0; i < data.size(); i += 4)
      std::reverse(data.begin() + i, data.begin() + i + 4);
    break;
  default:
    return std::nullopt;
  }

  rom.size = file_size;
  rom.crc1 = Common::swap32(&data[0x10]);
  rom.crc2 = Common::swap32(&data[0x14]);

  std::string name(reinterpret_cast<const char*>(&data[0x20]), 20);
  name.resize(std::min(name.find('\0'), name.size()));
  if (std::ranges::none_of(name, [](unsigned char c) { return c < 0x20 || c == 0x7F; }))
    rom.name = StripWhitespace(SHIFTJISToUTF8(name));

  const std::string code(reinterpret_cast<const char*>(&data[0x3B]), 4);
  if (std::ranges::all_of(code,
                          [](char c) { return Common::IsUpper(c) || (c >= '0' && c <= '9'); }))
    rom.game_code = code;
  std::tie(rom.country, rom.region) = GetN64Country(data[0x3E]);
  rom.revision = data[0x3F];
  return rom;
}

std::optional<N64Rom> ReadN64Rom(const std::string& path)
{
  File::IOFile file(path, "rb");
  std::array<u8, N64_HEADER_SIZE> header;
  if (!file || !file.ReadArray(&header))
    return std::nullopt;
  return ParseN64Header(header, file.GetSize());
}

std::string GetN64GameID(const N64Rom& rom, std::string_view file_name)
{
  if (!rom.game_code.empty())
    return rom.game_code;
  // As SConfig::MakeGameID has it for programs. It can never be a disc's ID, which has no dash.
  return fmt::format("ID-{}", WithoutExtension(file_name));
}

std::string GetN64Title(const N64Rom& rom, std::string_view file_name)
{
  std::string_view title = StripWhitespace(WithoutExtension(file_name));
  while (!title.empty() && (title.back() == ')' || title.back() == ']'))
  {
    const size_t open = title.rfind(title.back() == ')' ? '(' : '[');
    if (open == std::string_view::npos)
      break;
    title = StripWhitespace(title.substr(0, open));
  }
  if (!title.empty())
    return std::string(title);
  return rom.name.empty() ? std::string(WithoutExtension(file_name)) : rom.name;
}
}  // namespace DiscIO
