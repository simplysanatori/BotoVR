// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// Mario Kart Wii's hand steering and wide culling (Data/Sys/VRPatches/RMC) against fake memory: the
// wheel held by the grips turns the stick, a swing of the left hand throws the item, and the game's
// culling is changed during a race only.

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "Common/CommonPaths.h"
#include "Common/FileUtil.h"
#include "Core/VRPatch/MemoryAccess.h"
#include "Core/VRPatch/PatchScript.h"
#include "VideoCommon/VR/PatchFlags.h"

using namespace VRPatch;

namespace
{
class Memory final : public MemoryAccess
{
public:
  bool IsRAM(u32 address, u32 size) const override
  {
    return size != 0 && address >= 0x80000000 && u64{address} + size <= 0x81800000;
  }
  std::optional<u8> Read8(u32 a) const override { return Read<u8>(a); }
  std::optional<u16> Read16(u32 a) const override { return Read<u16>(a); }
  std::optional<u32> Read32(u32 a) const override { return Read<u32>(a); }
  std::optional<u64> Read64(u32 a) const override { return Read<u64>(a); }
  bool Write8(u32 a, u8 v) override { return Write<u8>(a, v); }
  bool Write16(u32 a, u16 v) override { return Write<u16>(a, v); }
  bool Write32(u32 a, u32 v) override { return Write<u32>(a, v); }
  bool Write64(u32 a, u64 v) override { return Write<u64>(a, v); }
  void InvalidateCode(u32, u32) override {}
  u32 Get(u32 a) const { return Read32(a).value_or(0); }

private:
  template <typename T>
  std::optional<T> Read(u32 address) const
  {
    if (!IsRAM(address, sizeof(T)))
      return std::nullopt;
    u64 value = 0;
    for (u32 i = 0; i < sizeof(T); ++i)
    {
      const auto it = m_bytes.find(address + i);
      value = value << 8 | (it == m_bytes.end() ? 0 : it->second);
    }
    return static_cast<T>(value);
  }
  template <typename T>
  bool Write(u32 address, T value)
  {
    if (!IsRAM(address, sizeof(T)))
      return false;
    for (u32 i = 0; i < sizeof(T); ++i)
      m_bytes[address + i] = static_cast<u8>(u64{value} >> (8 * (sizeof(T) - 1 - i)));
    return true;
  }
  std::map<u32, u8> m_bytes;
};

class Pads final : public PadResolver
{
public:
  std::vector<PadControl> Resolve(PadDevice device, u8, PadControlKind kind, std::string_view name,
                                  std::string* error) override
  {
    const bool nunchuk = device == PadDevice::Attachment;
    if (kind == PadControlKind::Stick && name == (nunchuk ? "Stick" : "Main Stick"))
      return {{std::string(name), "X"}, {std::string(name), "Y"}};
    if (kind == PadControlKind::Button && name == (nunchuk ? "Z" : "L"))
      return {{"Buttons", std::string(name)}};
    *error = "unknown";
    return {};
  }
};

constexpr u32 RACE_CONFIG = 0x80900000, RACE_MANAGER = 0x80901000, KARTS = 0x80902000;
constexpr u32 KART_LIST = 0x80903000, KART = 0x80904000, KART_PARTS = 0x80905000;
constexpr u32 KART_SETTINGS = 0x80906000;

struct Race
{
  Race()
  {
    memory.Write32(0x809BD728, RACE_CONFIG);
    memory.Write8(RACE_CONFIG + 0x24, 12);
    memory.Write8(RACE_CONFIG + 0x26, 1);
    memory.Write32(0x809BD730, RACE_MANAGER);
    memory.Write32(RACE_MANAGER + 0x28, 2);
    memory.Write32(0x809C18F8, KARTS);
    memory.Write32(KARTS + 0x20, KART_LIST);
    memory.Write32(KART_LIST, KART);
    memory.Write32(KART, KART_PARTS);
    memory.Write32(KART_PARTS, KART_SETTINGS);
    env.memory = &memory;
    env.input = &input;
    env.pad = &pad;
    env.game_id = "RMCP01";
    env.is_wii = true;
    env.scratch_base = 0x80002810;
    env.scratch_size = 0x10;
    Hand(0, -0.18f, -0.30f, -0.42f);
    Hand(1, 0.18f, -0.30f, -0.42f);
    VR::PatchFlags::Set({"mkw.first-person"});
  }
  ~Race() { VR::PatchFlags::Set({}); }

  void Hand(int hand, float x, float y, float z)
  {
    input.hands[hand].connected = true;
    input.hands[hand].rig.valid = true;
    input.hands[hand].rig.position = {x, y, z};
  }
  void Turn(float degrees)
  {
    const float a = degrees * 3.14159265f / 180;
    Hand(0, -0.18f * std::cos(a), -0.30f + 0.18f * std::sin(a), -0.42f);
    Hand(1, 0.18f * std::cos(a), -0.30f - 0.18f * std::sin(a), -0.42f);
  }
  void Squeeze(float value)
  {
    input.hands[0].squeeze = value;
    input.hands[1].squeeze = value;
  }

  Memory memory;
  VRInputFrame input;
  Pads pad;
  ScriptEnvironment env;
};

std::string ReadPatch(const std::string& id)
{
  std::string source;
  File::ReadFileToString(File::GetSysDirectory() + VRPATCHES_DIR "/RMC/" + id + ".lua", source);
  return source;
}

void PlayFields(PatchScript& script, Race& race, int fields = 1)
{
  for (int i = 0; i < fields; ++i)
  {
    ++race.env.field;
    ASSERT_TRUE(script.Call(Hook::OnFrame, race.env)) << script.Error();
  }
}

std::optional<double> Held(const PatchScript& script, PadDevice device, const std::string& name)
{
  const auto& holds = script.GetPadHolds();
  for (const auto& [key, value] : holds)
  {
    if (std::get<0>(key) == device && std::get<3>(key) == name)
      return value;
  }
  return std::nullopt;
}
}  // namespace

TEST(KartHandSteering, TheHeldWheelTurnsTheStick)
{
  Race race;
  PatchScript script("hand-steering");
  ASSERT_TRUE(script.Load(ReadPatch("hand-steering"), race.env)) << script.Error();
  ASSERT_TRUE(script.Call(Hook::OnLoad, race.env)) << script.Error();

  // Hands on the wheel, nothing squeezed: the stick stays the player's.
  PlayFields(script, race, 5);
  EXPECT_TRUE(script.GetPadHolds().empty());

  race.Squeeze(1.0f);
  PlayFields(script, race, 5);
  ASSERT_TRUE(Held(script, PadDevice::Attachment, "X"));
  EXPECT_NEAR(*Held(script, PadDevice::Attachment, "X"), 0.0, 0.01);
  // 45 of a kart's 90 degrees to the right, then back past the centre to the left.
  for (int i = 1; i <= 15; ++i)
  {
    race.Turn(i * 3.0f);
    PlayFields(script, race);
  }
  PlayFields(script, race, 40);
  EXPECT_NEAR(*Held(script, PadDevice::Attachment, "X"), 0.5, 0.02);
  EXPECT_NEAR(*Held(script, PadDevice::GCPad, "X"), 0.5, 0.02);
  for (int i = 14; i >= -40; --i)
  {
    race.Turn(i * 3.0f);
    PlayFields(script, race);
  }
  PlayFields(script, race, 40);
  EXPECT_NEAR(*Held(script, PadDevice::Attachment, "X"), -1.0, 0.001);

  // Let go.
  race.Turn(0);
  PlayFields(script, race);
  race.Squeeze(0.0f);
  PlayFields(script, race);
  EXPECT_FALSE(Held(script, PadDevice::Attachment, "X"));

  // A bike turns its handlebar half as far.
  race.memory.Write32(KART_SETTINGS, 1);
  PlayFields(script, race, 60);
  race.Squeeze(1.0f);
  PlayFields(script, race);
  for (int i = 1; i <= 15; ++i)
  {
    race.Turn(i * 1.5f);
    PlayFields(script, race);
  }
  PlayFields(script, race, 40);
  EXPECT_NEAR(*Held(script, PadDevice::Attachment, "X"), 0.5, 0.02);

  // The cockpit left: everything is the player's again.
  VR::PatchFlags::Set({});
  PlayFields(script, race);
  EXPECT_TRUE(script.GetPadHolds().empty());
}

TEST(KartHandSteering, GripsAwayFromTheWheelDoNotTakeIt)
{
  Race race;
  PatchScript script("hand-steering");
  ASSERT_TRUE(script.Load(ReadPatch("hand-steering"), race.env)) << script.Error();
  ASSERT_TRUE(script.Call(Hook::OnLoad, race.env)) << script.Error();
  race.Hand(0, -0.7f, -0.30f, -0.42f);
  race.Hand(1, 0.18f, -0.30f, 0.10f);
  PlayFields(script, race, 5);
  race.Squeeze(1.0f);
  PlayFields(script, race, 5);
  EXPECT_TRUE(script.GetPadHolds().empty());
}

TEST(KartHandSteering, ASwingThrowsTheItem)
{
  Race race;
  PatchScript script("hand-steering");
  ASSERT_TRUE(script.Load(ReadPatch("hand-steering"), race.env)) << script.Error();
  ASSERT_TRUE(script.Call(Hook::OnLoad, race.env)) << script.Error();

  const auto swing = [&](float step) {
    std::vector<std::pair<double, double>> played;
    race.Hand(0, -0.3f, -0.2f, -0.2f);
    PlayFields(script, race, 60);
    for (int i = 0; i < 40; ++i)
    {
      if (i < 10)
        race.Hand(0, -0.3f, -0.2f, -0.2f - step * i);
      PlayFields(script, race);
      if (const auto y = Held(script, PadDevice::Attachment, "Y"))
        played.emplace_back(*y, Held(script, PadDevice::Attachment, "Z").value_or(0));
    }
    return played;
  };
  // Ahead: the stick first, then the item button, then the stick a little longer.
  const auto ahead = swing(0.03f);
  ASSERT_GE(ahead.size(), 12u);
  EXPECT_EQ(ahead.front(), std::make_pair(1.0, 0.0));
  EXPECT_EQ(ahead.back(), std::make_pair(1.0, 0.0));
  EXPECT_NE(std::ranges::find(ahead, std::make_pair(1.0, 1.0)), ahead.end());
  EXPECT_TRUE(script.GetPadHolds().empty());
  const auto behind = swing(-0.03f);
  ASSERT_GE(behind.size(), 12u);
  EXPECT_EQ(behind.front().first, -1.0);
  // Reaching for something is too slow.
  EXPECT_TRUE(swing(0.012f).empty());
}

TEST(KartWideCulling, ChangesTheGameDuringARaceOnly)
{
  Race race;
  // The box test's 36 first words, as the patch has them, and the object test's two spots.
  const std::string source = ReadPatch("wide-culling");
  std::vector<u32> original;
  for (size_t at = source.find("local BOX_TEST = {"); original.size() < 36;)
  {
    at = source.find("0x", at);
    ASSERT_NE(at, std::string::npos);
    original.push_back(static_cast<u32>(std::stoul(source.substr(at + 2, 8), nullptr, 16)));
    at += 10;
  }
  const auto is_original = [&] {
    for (u32 i = 0; i < 36; ++i)
    {
      if (race.memory.Get(0x80086610 + i * 4) != original[i])
        return false;
    }
    return race.memory.Get(0x80787A14) == 0x60000001 && race.memory.Get(0x80787A74) == 0x60000001;
  };
  for (u32 i = 0; i < 36; ++i)
    race.memory.Write32(0x80086610 + i * 4, original[i]);
  for (const u32 at : {0x80787A14u, 0x80787A74u})
  {
    race.memory.Write32(at - 4, 0x88030020);
    race.memory.Write32(at, 0x60000001);
    race.memory.Write32(at + 4, 0x98030020);
  }
  // The camera's matrix: no rotation, 3 units along each axis.
  for (const u32 o : {0u, 20u, 40u})
    race.memory.Write32(0x802BBAB4 + 0x34 + o, 0x3F800000);
  for (const u32 o : {12u, 28u, 44u})
    race.memory.Write32(0x802BBAB4 + 0x34 + o, 0xC0400000);

  PatchScript script("wide-culling");
  ASSERT_TRUE(script.Load(source, race.env)) << script.Error();
  ASSERT_TRUE(script.Call(Hook::OnLoad, race.env)) << script.Error();
  // On the flat screen there is no view: nothing changes.
  PlayFields(script, race, 3);
  EXPECT_TRUE(is_original());

  race.input.head_view.valid = true;
  PlayFields(script, race);
  EXPECT_FALSE(is_original());
  EXPECT_EQ(race.memory.Get(0x80787A14), 0x60000000u);
  EXPECT_EQ(race.memory.Get(0x80787A74), 0x60000000u);
  // It ends before the function does.
  EXPECT_EQ(race.memory.Get(0x80086610 + 36 * 4), 0u);
  EXPECT_EQ(race.memory.Get(0x80002810), 0x40400000u);

  // Two screens, and no race.
  race.memory.Write8(RACE_CONFIG + 0x26, 2);
  PlayFields(script, race);
  EXPECT_TRUE(is_original());
  race.memory.Write8(RACE_CONFIG + 0x26, 1);
  PlayFields(script, race);
  EXPECT_FALSE(is_original());
  ASSERT_TRUE(script.Call(Hook::OnUnload, race.env)) << script.Error();
  EXPECT_TRUE(is_original());

  // Other code: left alone.
  race.memory.Write32(0x80086614, 0x12345678);
  PlayFields(script, race, 2);
  EXPECT_EQ(race.memory.Get(0x80086610), original[0]);
  EXPECT_EQ(race.memory.Get(0x80787A14), 0x60000001u);
}
