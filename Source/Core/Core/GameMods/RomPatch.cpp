// Copyright 2026 Boto VR contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/GameMods/RomPatch.h"

#include <algorithm>
#include <array>
#include <mutex>

#include <fmt/format.h>

#include "Common/Contains.h"
#include "Common/IOFile.h"
#include "Common/Logging/Log.h"
#include "Common/Swap.h"
#include "Core/GameMods/GameModsInternal.h"
#include "DiscIO/N64Rom.h"

namespace GameMods
{
namespace
{
// More than any N64 game has. A damaged patch must not ask for all of the memory.
constexpr u64 MAX_SIZE = 128 * 1024 * 1024;

class Reader
{
public:
  explicit Reader(std::span<const u8> data) : m_data(data) {}

  bool Good() const { return m_good; }
  bool AtEnd() const { return m_data.empty(); }
  std::span<const u8> Take(u64 size)
  {
    if (size > m_data.size())
    {
      m_good = false;
      m_data = {};
      return {};
    }
    const std::span<const u8> taken = m_data.first(size);
    m_data = m_data.subspan(size);
    return taken;
  }
  u8 Byte()
  {
    const std::span<const u8> byte = Take(1);
    return byte.empty() ? 0 : byte[0];
  }
  // Seven bits a byte, the highest first.
  u64 Number()
  {
    u64 value = 0;
    for (int i = 0; i < 9; ++i)
    {
      const u8 byte = Byte();
      value = value << 7 | (byte & 0x7F);
      if (!(byte & 0x80))
        return value;
    }
    m_good = false;
    return 0;
  }

private:
  std::span<const u8> m_data;
  bool m_good = true;
};

enum class Type : u8
{
  None,
  Add,
  Run,
  Copy,
};
struct Instruction
{
  Type type = Type::None;
  u8 size = 0;  // 0: it follows
  u8 mode = 0;
};
using InstructionPair = std::array<Instruction, 2>;

constexpr int NEAR_COUNT = 4;
constexpr int SAME = 3;
constexpr int MODES = 2 + NEAR_COUNT + SAME;

// RFC 3284, section 5.6.
constexpr std::array<InstructionPair, 256> MakeInstructions()
{
  std::array<InstructionPair, 256> table{};
  size_t at = 0;
  table[at++][0] = {Type::Run, 0, 0};
  for (u8 size = 0; size <= 17; ++size)
    table[at++][0] = {Type::Add, size, 0};
  for (u8 mode = 0; mode < MODES; ++mode)
  {
    table[at++][0] = {Type::Copy, 0, mode};
    for (u8 size = 4; size <= 18; ++size)
      table[at++][0] = {Type::Copy, size, mode};
  }
  for (u8 mode = 0; mode < MODES; ++mode)
  {
    for (u8 add = 1; add <= 4; ++add)
    {
      for (u8 copy = 4; copy <= (mode < 6 ? 6 : 4); ++copy)
        table[at++] = {Instruction{Type::Add, add, 0}, Instruction{Type::Copy, copy, mode}};
    }
  }
  for (u8 mode = 0; mode < MODES; ++mode)
    table[at++] = {Instruction{Type::Copy, 4, mode}, Instruction{Type::Add, 1, 0}};
  return table;
}
constexpr std::array<InstructionPair, 256> INSTRUCTIONS = MakeInstructions();

u32 Adler32(std::span<const u8> data)
{
  u32 a = 1;
  u32 b = 0;
  for (const u8 byte : data)
  {
    a = (a + byte) % 65521;
    b = (b + a) % 65521;
  }
  return b << 16 | a;
}

// One window of the patch, onto the end of `out`.
bool ApplyWindow(Reader* patch, std::span<const u8> source, std::vector<u8>* out)
{
  constexpr u8 FROM_SOURCE = 1, FROM_TARGET = 2, HAS_ADLER32 = 4;
  const u8 flags = patch->Byte();
  if ((flags & ~(FROM_SOURCE | FROM_TARGET | HAS_ADLER32)) ||
      (flags & (FROM_SOURCE | FROM_TARGET)) == (FROM_SOURCE | FROM_TARGET))
  {
    return false;
  }
  const size_t start = out->size();
  u64 segment_size = 0;
  u64 segment_at = 0;
  if (flags & (FROM_SOURCE | FROM_TARGET))
  {
    segment_size = patch->Number();
    segment_at = patch->Number();
    const u64 whole = flags & FROM_SOURCE ? source.size() : start;
    if (segment_size > whole || segment_at > whole - segment_size)
      return false;
  }
  patch->Number();  // the size of all that follows
  const u64 size = patch->Number();
  const u8 compressed = patch->Byte();
  const u64 data_size = patch->Number();
  const u64 instructions_size = patch->Number();
  const u64 addresses_size = patch->Number();
  u32 adler = 0;
  if (flags & HAS_ADLER32)
  {
    for (int i = 0; i < 4; ++i)
      adler = adler << 8 | patch->Byte();
  }
  Reader data(patch->Take(data_size));
  Reader instructions(patch->Take(instructions_size));
  Reader addresses(patch->Take(addresses_size));
  if (!patch->Good() || compressed != 0 || size > MAX_SIZE - start)
    return false;
  const size_t end = start + size;
  out->reserve(end);

  std::array<u64, NEAR_COUNT> near_addresses{};
  std::array<u64, SAME * 256> same_addresses{};
  size_t next_near = 0;
  while (!instructions.AtEnd())
  {
    for (const Instruction& instruction : INSTRUCTIONS[instructions.Byte()])
    {
      if (instruction.type == Type::None)
        continue;
      const u64 count = instruction.size ? instruction.size : instructions.Number();
      if (!instructions.Good() || count > end - out->size())
        return false;
      if (instruction.type == Type::Add)
      {
        const std::span<const u8> bytes = data.Take(count);
        out->insert(out->end(), bytes.begin(), bytes.end());
        if (!data.Good())
          return false;
        continue;
      }
      if (instruction.type == Type::Run)
      {
        out->insert(out->end(), count, data.Byte());
        if (!data.Good())
          return false;
        continue;
      }
      const u64 here = segment_size + (out->size() - start);
      u64 address;
      if (instruction.mode == 0)
        address = addresses.Number();
      else if (instruction.mode == 1)
        address = here - addresses.Number();
      else if (instruction.mode < 2 + NEAR_COUNT)
        address = near_addresses[instruction.mode - 2] + addresses.Number();
      else
        address = same_addresses[(instruction.mode - 2 - NEAR_COUNT) * 256 + addresses.Byte()];
      if (!addresses.Good() || address >= here)
        return false;
      near_addresses[next_near] = address;
      next_near = (next_near + 1) % NEAR_COUNT;
      same_addresses[address % same_addresses.size()] = address;
      // One by one: a copy may read what it has just written.
      for (u64 i = 0; i < count; ++i, ++address)
      {
        out->push_back(address >= segment_size ? (*out)[start + (address - segment_size)] :
                       flags & FROM_SOURCE     ? source[segment_at + address] :
                                                 (*out)[segment_at + address]);
      }
    }
  }
  return out->size() == end &&
         (!(flags & HAS_ADLER32) || Adler32(std::span(*out).subspan(start)) == adler);
}

void MakeBigEndian(DiscIO::N64ByteOrder order, std::vector<u8>* rom)
{
  const size_t unit = order == DiscIO::N64ByteOrder::ByteSwapped  ? 2 :
                      order == DiscIO::N64ByteOrder::LittleEndian ? 4 :
                                                                    0;
  for (size_t at = 0; unit && at + unit <= rom->size(); at += unit)
    std::reverse(rom->begin() + at, rom->begin() + at + unit);
}
}  // namespace

std::optional<std::vector<u8>> ApplyXdelta(std::span<const u8> source, std::span<const u8> patch)
{
  Reader reader(patch);
  // The magic number and the version.
  const std::span<const u8> magic = reader.Take(4);
  if (!std::ranges::equal(magic, std::array<u8, 4>{0xD6, 0xC3, 0xC4, 0}))
    return std::nullopt;
  constexpr u8 HAS_APPLICATION_HEADER = 4;  // the others are for compression and own instructions
  const u8 flags = reader.Byte();
  if (flags & ~HAS_APPLICATION_HEADER)
    return std::nullopt;
  if (flags & HAS_APPLICATION_HEADER)
    reader.Take(reader.Number());

  std::vector<u8> out;
  while (reader.Good() && !reader.AtEnd())
  {
    if (!ApplyWindow(&reader, source, &out))
      return std::nullopt;
  }
  if (!reader.Good() || out.empty())
    return std::nullopt;
  return out;
}

namespace
{
std::mutex s_in_use_mutex;
std::string s_in_use;

void SetRomPatchInUse(std::string id)
{
  std::lock_guard lock(s_in_use_mutex);
  s_in_use = std::move(id);
}
}  // namespace

std::string GetRomPatchInUse()
{
  std::lock_guard lock(s_in_use_mutex);
  return s_in_use;
}

RomPatchResult ApplyRomPatch(const std::string& game_id, std::vector<u8>* rom,
                             const std::optional<std::string>& id)
{
  using namespace Internal;
  SetRomPatchInUse({});
  const std::optional<EnabledRomPatch> patch = GetEnabledRomPatch(game_id, id);
  if (!patch)
    return {};
  const auto fail = [&](const char* why) {
    WARN_LOG_FMT(BOOT, "N64: {} is not used: {}", patch->name, why);
    return RomPatchResult{{}, fmt::format("The game starts without {}: {}", patch->name, why)};
  };

  const auto header =
      rom->size() < DiscIO::N64_HEADER_SIZE ?
          std::nullopt :
          DiscIO::ParseN64Header(std::span(*rom).first(DiscIO::N64_HEADER_SIZE), rom->size());
  const std::string rom_id =
      header ? fmt::format("{}-{:08X}{:08X}", header->game_code, header->crc1, header->crc2) : "";
  if (!Common::Contains(patch->rom_ids, rom_id))
    return fail("it is for another version of the game.");

  File::IOFile file(patch->path, "rb");
  std::vector<u8> data(file ? file.GetSize() : 0);
  if (data.empty() || !file.ReadBytes(data.data(), data.size()))
    return fail("its file could not be read.");

  std::vector<u8> source = *rom;
  MakeBigEndian(header->byte_order, &source);
  std::optional<std::vector<u8>> patched = ApplyXdelta(source, data);
  if (!patched || patched->size() < DiscIO::N64_HEADER_SIZE ||
      !DiscIO::ParseN64Header(std::span(*patched).first(DiscIO::N64_HEADER_SIZE), patched->size()))
  {
    return fail("its patch does not fit this file.");
  }
  *rom = std::move(*patched);
  SetRomPatchInUse(patch->id);
  NOTICE_LOG_FMT(BOOT, "N64: {} is on", patch->name);
  return {patch->name, {}};
}
}  // namespace GameMods
