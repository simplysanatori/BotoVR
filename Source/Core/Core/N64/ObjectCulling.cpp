// Copyright 2026 Boto VR contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/N64/ObjectCulling.h"

#include <algorithm>
#include <array>
#include <cstring>

namespace N64
{
namespace
{
// The start of a function that says whether an object is in view, up to where it starts to measure,
// and what goes there in its place: the answer is yes.
struct Check
{
  std::span<const u32> start;
  std::span<const u32> measure;  // a 0xFFFF at its end is an address of any value
  std::array<u32, 2> yes;
};

// Super Mario 64. No object that the game hides itself gets past the first lines:
//   lh    t6, 2(a0)
//   andi  t7, t6, 0x10
//   beqz  t7, +3
//   nop
//   b     to the end
//   move  v0, zero
constexpr std::array<u32, 6> MARIO_START{0x848E0002, 0x31CF0010, 0x11E00003,
                                         0x00000000, 0x10000071, 0x00001025};
constexpr std::array<u32, 2> MARIO_MEASURE{0x8C980014, 0xAFB80008};  // lw t8, 20(a0); sw t8, 8(sp)
// The same function in the mods that are built with optimization, such as Arguably Better Edition:
// it returns where the other goes to the end.
constexpr std::array<u32, 7> MARIO_FAST_START{0x848E0002, 0x3C188030, 0x31CF0010, 0x11E00003,
                                              0x00000000, 0x03E00008, 0x00001025};
constexpr std::array<u32, 2> MARIO_FAST_MEASURE{0x8F18FFFF, 0x3C013F00};  // lw t8, ?(t8); lui at

constexpr std::array<Check, 2> MARIO_CHECKS{{
    {MARIO_START, MARIO_MEASURE, {0x1000006F, 0x24020001}},            // b to the end; li v0, 1
    {MARIO_FAST_START, MARIO_FAST_MEASURE, {0x03E00008, 0x24020001}},  // jr ra; li v0, 1
}};
// The game's code is all in here.
constexpr size_t MARIO_END = 0x400000;

bool IsAt(std::span<const u8> memory, size_t at, std::span<const u32> words)
{
  if (at + words.size_bytes() > memory.size())
    return false;
  for (const u32 word : words)
  {
    u32 value;
    std::memcpy(&value, memory.data() + at, sizeof(value));
    if (value != word && ((word & 0xFFFF) != 0xFFFF || (value | 0xFFFF) != word))
      return false;
    at += sizeof(word);
  }
  return true;
}
}  // namespace

bool HasObjectCulling(std::string_view game_code)
{
  return game_code.starts_with("NSM");
}

std::vector<BotoN64Code> FindObjectCulling(std::string_view game_code, std::span<const u8> memory)
{
  if (!HasObjectCulling(game_code))
    return {};
  const size_t end = std::min(memory.size(), MARIO_END);
  for (size_t at = 0; at + sizeof(u32) <= end; at += sizeof(u32))
  {
    for (const Check& check : MARIO_CHECKS)
    {
      if (!IsAt(memory, at, check.start))
        continue;
      const size_t measure = at + check.start.size_bytes();
      // Or it is there already, from a state.
      if (!IsAt(memory, measure, check.measure) && !IsAt(memory, measure, check.yes))
        continue;
      std::vector<BotoN64Code> code;
      for (size_t i = 0; i < check.yes.size(); ++i)
      {
        const u32 address = 0x81000000 | static_cast<u32>(measure + i * sizeof(u32));
        code.push_back({address, static_cast<u16>(check.yes[i] >> 16)});
        code.push_back({address + 2, static_cast<u16>(check.yes[i])});
      }
      return code;
    }
  }
  return {};
}
}  // namespace N64
