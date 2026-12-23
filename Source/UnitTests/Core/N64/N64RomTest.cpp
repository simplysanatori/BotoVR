// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#ifdef USE_RETRO_ACHIEVEMENTS
#include <rcheevos/include/rc_consoles.h>
#include <rcheevos/include/rc_hash.h>
#endif

#include "Common/CommonTypes.h"
#include "Common/FileUtil.h"
#include "Common/IOFile.h"
#include "DiscIO/N64Rom.h"

namespace
{
using DiscIO::N64ByteOrder;

constexpr u64 SIZE = 0x100000;

// Made up, big-endian.
std::vector<u8> MakeHeader(std::string_view name, std::string_view code, u8 revision)
{
  std::vector<u8> header(DiscIO::N64_HEADER_SIZE);
  const std::array<u8, 4> magic{0x80, 0x37, 0x12, 0x40};
  std::ranges::copy(magic, header.begin());
  const std::array<u8, 8> crcs{0x01, 0x23, 0x45, 0x67, 0x89, 0xAB, 0xCD, 0xEF};
  std::ranges::copy(crcs, header.begin() + 0x10);
  std::fill_n(header.begin() + 0x20, 20, u8(' '));
  std::ranges::copy(name, header.begin() + 0x20);
  std::ranges::copy(code, header.begin() + 0x3B);
  header[0x3F] = revision;
  return header;
}

std::vector<u8> Reorder(std::vector<u8> data, size_t unit)
{
  for (size_t i = 0; i + unit <= data.size(); i += unit)
    std::reverse(data.begin() + i, data.begin() + i + unit);
  return data;
}
}  // namespace

TEST(N64Rom, EveryByteOrderReadsTheSame)
{
  const std::vector<u8> header = MakeHeader("MADE UP GAME", "NZZE", 2);
  for (const auto& [unit, order] :
       {std::pair{1, N64ByteOrder::BigEndian}, std::pair{2, N64ByteOrder::ByteSwapped},
        std::pair{4, N64ByteOrder::LittleEndian}})
  {
    const auto rom = DiscIO::ParseN64Header(Reorder(header, unit), SIZE);
    ASSERT_TRUE(rom) << unit;
    EXPECT_EQ(rom->byte_order, order);
    EXPECT_EQ(rom->name, "MADE UP GAME");
    EXPECT_EQ(rom->game_code, "NZZE");
    EXPECT_EQ(rom->country, DiscIO::Country::USA);
    EXPECT_EQ(rom->region, DiscIO::Region::NTSC_U);
    EXPECT_EQ(rom->revision, 2);
    EXPECT_EQ(rom->crc1, 0x01234567u);
    EXPECT_EQ(rom->crc2, 0x89ABCDEFu);
    EXPECT_EQ(rom->size, SIZE);
  }
}

TEST(N64Rom, Regions)
{
  const auto region = [](char country) {
    const std::string code = std::string("NZZ") + country;
    return DiscIO::ParseN64Header(MakeHeader("X", code, 0), SIZE)->region;
  };
  EXPECT_EQ(region('J'), DiscIO::Region::NTSC_J);
  for (const char pal : std::string_view("DFIPSUXY"))
    EXPECT_EQ(region(pal), DiscIO::Region::PAL) << pal;
  EXPECT_EQ(region('7'), DiscIO::Region::Unknown);
}

TEST(N64Rom, BrokenHeaders)
{
  const std::vector<u8> header = MakeHeader("MADE UP GAME", "NZZE", 0);
  EXPECT_FALSE(DiscIO::ParseN64Header({}, SIZE));
  for (size_t size = 0; size < header.size(); ++size)
    EXPECT_FALSE(DiscIO::ParseN64Header(std::span(header).first(size), SIZE)) << size;
  // A file that ends before the boot code does, and one the core cannot hold.
  EXPECT_FALSE(DiscIO::ParseN64Header(header, header.size()));
  EXPECT_FALSE(DiscIO::ParseN64Header(header, 0x100000000));
  // An incomplete download, zeros from the start.
  EXPECT_FALSE(DiscIO::ParseN64Header(std::vector<u8>(DiscIO::N64_HEADER_SIZE), SIZE));
  // Cut off in the middle of a word.
  EXPECT_TRUE(DiscIO::ParseN64Header(header, SIZE + 1));
  EXPECT_FALSE(DiscIO::ParseN64Header(Reorder(header, 2), SIZE + 1));
  EXPECT_FALSE(DiscIO::ParseN64Header(Reorder(header, 4), SIZE + 2));
}

TEST(N64Rom, HomebrewWithoutACode)
{
  const auto rom = DiscIO::ParseN64Header(MakeHeader("", std::string_view("N\0\0\0", 4), 0), SIZE);
  ASSERT_TRUE(rom);
  EXPECT_EQ(rom->name, "");
  EXPECT_EQ(rom->game_code, "");
  EXPECT_EQ(DiscIO::GetN64GameID(*rom, "Made Up.z64"), "ID-Made Up");

  // Bytes that are no text do not become a name.
  EXPECT_EQ(DiscIO::ParseN64Header(MakeHeader("A\x01\x02", "NZZE", 0), SIZE)->name, "");
}

TEST(N64Rom, Titles)
{
  DiscIO::N64Rom rom;
  rom.name = "MADE UP";
  rom.game_code = "NZZE";
  EXPECT_EQ(DiscIO::GetN64GameID(rom, "Made Up (USA).z64"), "NZZE");
  EXPECT_EQ(DiscIO::GetN64Title(rom, "Made Up (USA) (Rev 1).z64"), "Made Up");
  EXPECT_EQ(DiscIO::GetN64Title(rom, "Made Up [!].v64"), "Made Up");
  EXPECT_EQ(DiscIO::GetN64Title(rom, "Made (Up) 64.n64"), "Made (Up) 64");
  EXPECT_EQ(DiscIO::GetN64Title(rom, "Made Up).z64"), "Made Up)");
  EXPECT_EQ(DiscIO::GetN64Title(rom, "(USA).z64"), "MADE UP");
  rom.name.clear();
  EXPECT_EQ(DiscIO::GetN64Title(rom, "(USA).z64"), "(USA)");
}

TEST(N64Rom, Extensions)
{
  for (const char* const extension : {".z64", ".n64", ".v64", ".Z64"})
    EXPECT_TRUE(DiscIO::IsN64Extension(extension)) << extension;
  for (const char* const extension : {"", "z64", ".bin", ".iso", ".z6", ".z641"})
    EXPECT_FALSE(DiscIO::IsN64Extension(extension)) << extension;
}

TEST(N64Rom, Files)
{
  const std::string directory = File::CreateTempDir();
  ASSERT_FALSE(directory.empty());
  // The extension says .z64, the bytes .v64.
  const std::string path = directory + "/Made Up (Europe).z64";
  std::vector<u8> data = MakeHeader("MADE UP GAME", "NZZP", 0);
  EXPECT_FALSE(DiscIO::ReadN64Rom(path));
  EXPECT_FALSE(DiscIO::ReadN64Rom(directory));

  ASSERT_TRUE(File::IOFile(path, "wb").WriteBytes(data.data(), 10));
  EXPECT_FALSE(DiscIO::ReadN64Rom(path));

  data.resize(0x2000);
  data = Reorder(std::move(data), 2);
  ASSERT_TRUE(File::IOFile(path, "wb").WriteBytes(data.data(), data.size()));
  const auto rom = DiscIO::ReadN64Rom(path);
  ASSERT_TRUE(rom);
  EXPECT_EQ(rom->byte_order, N64ByteOrder::ByteSwapped);
  EXPECT_EQ(rom->region, DiscIO::Region::PAL);
  EXPECT_EQ(rom->size, 0x2000u);
  File::DeleteDirRecursively(directory);
}

#ifdef USE_RETRO_ACHIEVEMENTS
// RetroAchievements knows a game by the MD5 of its big-endian bytes, whatever order the file has.
TEST(N64Rom, HashForAchievements)
{
  std::vector<u8> data = MakeHeader("MADE UP GAME", "NZZE", 0);
  data.resize(0x4000);
  for (size_t i = DiscIO::N64_HEADER_SIZE; i < data.size(); ++i)
    data[i] = static_cast<u8>(i * 7 + (i >> 8));

  std::array<std::array<char, 33>, 3> hashes{};
  for (size_t i = 0; i < hashes.size(); ++i)
  {
    const size_t unit = size_t{1} << i;
    const std::vector<u8> file = unit == 1 ? data : Reorder(data, unit);
    EXPECT_EQ(rc_hash_generate_from_buffer(hashes[i].data(), RC_CONSOLE_NINTENDO_64, file.data(),
                                           file.size()),
              1)
        << unit;
  }
  EXPECT_EQ(std::string_view(hashes[0].data()).size(), 32u);
  EXPECT_STREQ(hashes[0].data(), hashes[1].data());
  EXPECT_STREQ(hashes[0].data(), hashes[2].data());
}
#endif
