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
// Super Mario 64, the start of the function that says whether an object is in view. No object that
// the game hides itself gets past its first lines:
//   lh    t6, 2(a0)
//   andi  t7, t6, 0x10
//   beqz  t7, +3
//   nop
//   b     to the end
//   move  v0, zero
// and here the measuring starts. In its place: go to the end, and the answer is yes.
constexpr std::array<u32, 6> MARIO_START{0x848E0002, 0x31CF0010, 0x11E00003,
                                         0x00000000, 0x10000071, 0x00001025};
constexpr std::array<u32, 2> MARIO_MEASURE{0x8C980014, 0xAFB80008};  // lw t8, 20(a0); sw t8, 8(sp)
constexpr std::array<u32, 2> MARIO_YES{0x1000006F, 0x24020001};      // b to the end; li v0, 1
// The game's code is all in here.
constexpr size_t MARIO_END = 0x400000;

bool IsAt(std::span<const u8> memory, size_t at, std::span<const u32> words)
{
  return at + words.size_bytes() <= memory.size() &&
         std::memcmp(memory.data() + at, words.data(), words.size_bytes()) == 0;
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
    if (!IsAt(memory, at, MARIO_START))
      continue;
    const size_t measure = at + sizeof(MARIO_START);
    // Or it is there already, from a state.
    if (!IsAt(memory, measure, MARIO_MEASURE) && !IsAt(memory, measure, MARIO_YES))
      continue;
    std::vector<BotoN64Code> code;
    for (size_t i = 0; i < MARIO_YES.size(); ++i)
    {
      const u32 address = 0x81000000 | static_cast<u32>(measure + i * sizeof(u32));
      code.push_back({address, static_cast<u16>(MARIO_YES[i] >> 16)});
      code.push_back({address + 2, static_cast<u16>(MARIO_YES[i])});
    }
    return code;
  }
  return {};
}
}  // namespace N64
