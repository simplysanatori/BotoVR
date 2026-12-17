// Copyright 2026 Boto VR contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <vector>

#include "Common/VR/GamepadMerge.h"

using Common::VR::ClassifyGamepad;
using Common::VR::EchoGuard;
using Common::VR::GamepadKind;
using Common::VR::GamepadMerger;
using Common::VR::GamepadState;
using Controllers = std::array<Common::VR::OpenXRControllerState, 2>;

namespace
{
constexpr s64 MS = 1'000'000;

GamepadState MakePad(int id, u16 vendor, u16 product, bool steam = false)
{
  GamepadState pad;
  pad.id = id;
  pad.name = "Pad";
  pad.vendor = vendor;
  pad.product = product;
  pad.steam_virtual = steam;
  return pad;
}

Controllers Connected()
{
  Controllers c{};
  c[0].connected = c[1].connected = true;
  return c;
}

bool Has(const std::vector<std::string>& notes, const std::string& text)
{
  return std::any_of(notes.begin(), notes.end(),
                     [&](const std::string& note) { return note.find(text) != std::string::npos; });
}
}  // namespace

TEST(VRGamepadMerge, TellsPadsApart)
{
  // The Steam Controller (2026), through Steam Input or not.
  EXPECT_EQ(ClassifyGamepad(MakePad(1, 0x28de, 0x1302, true)), GamepadKind::Gamepad);
  EXPECT_EQ(ClassifyGamepad(MakePad(1, 0x28de, 0x1303)), GamepadKind::Gamepad);
  EXPECT_EQ(ClassifyGamepad(MakePad(1, 0x28de, 0x1205, true)), GamepadKind::Gamepad);
  // Xbox, DualSense, 8BitDo.
  EXPECT_EQ(ClassifyGamepad(MakePad(1, 0x045e, 0x0b13, true)), GamepadKind::Gamepad);
  EXPECT_EQ(ClassifyGamepad(MakePad(1, 0x054c, 0x0ce6)), GamepadKind::Gamepad);
  EXPECT_EQ(ClassifyGamepad(MakePad(1, 0x2dc8, 0x6101)), GamepadKind::Gamepad);
  // Steam's pad with no word of what is behind it.
  EXPECT_EQ(ClassifyGamepad(MakePad(1, 0x28de, 0x11ff, true)), GamepadKind::Unknown);
  EXPECT_EQ(ClassifyGamepad(MakePad(1, 0, 0, true)), GamepadKind::Unknown);
  // Valve's, and not one of its gamepads: the VR controllers.
  EXPECT_EQ(ClassifyGamepad(MakePad(1, 0x28de, 0x11e0, true)), GamepadKind::OwnControllers);
}

TEST(VRGamepadMerge, AGamepadPlaysAsTheControllers)
{
  GamepadMerger merger;
  GamepadState pad = MakePad(7, 0x28de, 0x1302, true);
  pad.controllers[1].primary_button = true;  // A
  pad.controllers[1].menu_button = true;
  pad.controllers[0].dpad_left = true;
  pad.controllers[0].trigger_value = 0.8f;
  pad.controllers[0].trigger_button = true;
  pad.controllers[0].thumbstick_x = 0.6f;
  pad.controllers[1].thumbstick_y = -0.3f;

  Controllers c = Connected();
  c[1].secondary_button = true;  // the VR controller's B
  c[1].thumbstick_y = 0.9f;      // pushed further than the pad's
  c[0].trigger_value = 0.2f;
  EXPECT_EQ(merger.Merge(&c, {pad}, 10 * MS), std::vector<int>{7});
  EXPECT_TRUE(c[1].primary_button);
  EXPECT_TRUE(c[1].secondary_button);
  EXPECT_TRUE(c[1].menu_button);
  EXPECT_TRUE(c[0].dpad_left);
  EXPECT_TRUE(c[0].trigger_button);
  EXPECT_FLOAT_EQ(c[0].trigger_value, 0.8f);
  EXPECT_FLOAT_EQ(c[0].thumbstick_x, 0.6f);
  EXPECT_FLOAT_EQ(c[1].thumbstick_y, 0.9f);
  // Tracking is the VR controllers'.
  EXPECT_TRUE(c[0].connected);
  EXPECT_TRUE(Has(merger.TakeNotes(), "a gamepad"));
  EXPECT_TRUE(merger.TakeNotes().empty());

  // Alone, with the VR controllers put down.
  Controllers none{};
  EXPECT_EQ(merger.Merge(&none, {pad}, 20 * MS), std::vector<int>{7});
  EXPECT_TRUE(none[1].primary_button);
  EXPECT_FALSE(none[0].connected);

  // Unplugged.
  Controllers after = Connected();
  EXPECT_TRUE(merger.Merge(&after, {}, 30 * MS).empty());
  EXPECT_FALSE(after[1].primary_button);
  EXPECT_TRUE(Has(merger.TakeNotes(), "is gone"));
}

TEST(VRGamepadMerge, TheControllersOwnPadIsLeftOut)
{
  GamepadMerger merger;
  GamepadState pad = MakePad(3, 0x28de, 0x11e0, true);
  pad.controllers[1].primary_button = true;
  Controllers c = Connected();
  EXPECT_TRUE(merger.Merge(&c, {pad}, MS).empty());
  EXPECT_FALSE(c[1].primary_button);
}

TEST(VRGamepadMerge, AnEchoNeverPlays)
{
  GamepadMerger merger;
  GamepadState pad = MakePad(4, 0x28de, 0x11ff, true);
  s64 now = 0;
  // Three presses of A, the pad's a little after or before the VR controller's.
  for (int press = 0; press < 3; ++press)
  {
    const bool pad_first = press == 1;
    for (int step = 0; step < 4; ++step)
    {
      now += 20 * MS;
      Controllers c = Connected();
      c[1].primary_button = pad_first ? step >= 1 && step < 3 : step < 2;
      pad.controllers[1].primary_button = pad_first ? step < 2 : step >= 1 && step < 3;
      const bool own = c[1].primary_button;
      merger.Merge(&c, {pad}, now);
      // Never more than the VR controller's own press.
      EXPECT_EQ(c[1].primary_button, own) << press << " " << step;
    }
    now += 300 * MS;
  }
  EXPECT_TRUE(Has(merger.TakeNotes(), "own pad"));

  // From here on nothing of it, alone or not.
  Controllers c = Connected();
  pad.controllers[1].secondary_button = true;
  pad.controllers[0].thumbstick_x = 1.0f;
  EXPECT_TRUE(merger.Merge(&c, {pad}, now + 500 * MS).empty());
  EXPECT_FALSE(c[1].secondary_button);
  EXPECT_FLOAT_EQ(c[0].thumbstick_x, 0.0f);
}

TEST(VRGamepadMerge, AnUnknownPadOnItsOwnIsAGamepad)
{
  GamepadMerger merger;
  GamepadState pad = MakePad(5, 0x28de, 0x11ff, true);
  s64 now = 0;
  int seen = 0;
  // Beside the VR controllers, which press nothing: a press plays once the window has passed.
  for (int press = 0; press < 3; ++press)
  {
    for (int step = 0; step < 10; ++step)
    {
      now += 20 * MS;
      Controllers c = Connected();
      pad.controllers[1].primary_button = step < 8;
      merger.Merge(&c, {pad}, now);
      if (step < 3)
        EXPECT_FALSE(c[1].primary_button) << press << " " << step;
      if (step == 6)
        seen += c[1].primary_button;
      if (step >= 8)
        EXPECT_FALSE(c[1].primary_button);
    }
  }
  EXPECT_EQ(seen, 3);
  EXPECT_TRUE(Has(merger.TakeNotes(), "a gamepad, plays"));
  // Known now: at once.
  Controllers c = Connected();
  pad.controllers[1].secondary_button = true;
  merger.Merge(&c, {pad}, now + 20 * MS);
  EXPECT_TRUE(c[1].secondary_button);
}

TEST(VRGamepadMerge, AnUnknownPadWithoutControllersPlaysAtOnce)
{
  GamepadMerger merger;
  GamepadState pad = MakePad(6, 0x28de, 0x11ff, true);
  pad.controllers[1].primary_button = true;
  pad.controllers[0].thumbstick_y = 0.7f;
  Controllers c{};
  EXPECT_EQ(merger.Merge(&c, {pad}, MS), std::vector<int>{6});
  EXPECT_TRUE(c[1].primary_button);
  EXPECT_FLOAT_EQ(c[0].thumbstick_y, 0.7f);
}

TEST(VRGamepadMerge, AnUnknownPadsStickWaitsForTheControllers)
{
  GamepadMerger merger;
  GamepadState pad = MakePad(8, 0x28de, 0x11ff, true);
  pad.controllers[0].thumbstick_x = 1.0f;
  Controllers c = Connected();
  c[0].thumbstick_x = 0.5f;
  merger.Merge(&c, {pad}, MS);
  EXPECT_FLOAT_EQ(c[0].thumbstick_x, 0.5f);
  Controllers rest = Connected();
  merger.Merge(&rest, {pad}, 2 * MS);
  EXPECT_FLOAT_EQ(rest[0].thumbstick_x, 1.0f);
}

TEST(VRGamepadMerge, PaddlesAreNotTheGrips)
{
  GamepadMerger merger;
  GamepadState pad = MakePad(10, 0x28de, 0x1302, true);
  pad.controllers[0].squeeze_button = pad.controllers[1].squeeze_button = true;
  pad.controllers[0].squeeze_value = pad.controllers[1].squeeze_value = 1.0f;
  Controllers c = Connected();
  merger.Merge(&c, {pad}, MS);
  EXPECT_FALSE(c[0].squeeze_button);
  EXPECT_FALSE(c[1].squeeze_button);
  EXPECT_FLOAT_EQ(c[1].squeeze_value, 0.0f);
}

TEST(VRGamepadMerge, OnlyAPadInHandRumbles)
{
  constexpr s64 S = 1000 * MS;
  GamepadMerger merger;
  GamepadState pad = MakePad(11, 0x28de, 0x1302, true);
  Controllers c = Connected();
  // Connected and never touched: it plays, and does not rumble.
  EXPECT_EQ(merger.Merge(&c, {pad}, 1 * S), std::vector<int>{11});
  EXPECT_TRUE(merger.GetInHand(1 * S).empty());
  pad.controllers[0].thumbstick_x = 0.5f;
  merger.Merge(&c, {pad}, 2 * S);
  EXPECT_EQ(merger.GetInHand(2 * S), std::vector<int>{11});
  pad.controllers[0].thumbstick_x = 0.0f;
  merger.Merge(&c, {pad}, 50 * S);
  EXPECT_EQ(merger.GetInHand(50 * S), std::vector<int>{11});
  merger.Merge(&c, {pad}, 70 * S);
  EXPECT_TRUE(merger.GetInHand(70 * S).empty());
}

TEST(VRGamepadMerge, NamesLoseSerialNumbers)
{
  GamepadMerger merger;
  GamepadState pad = MakePad(9, 0x28de, 0x1303);
  pad.name = "Steam Ctrl (BT) FXA9963505CAB";
  Controllers c{};
  merger.Merge(&c, {pad}, MS);
  const std::vector<std::string> notes = merger.TakeNotes();
  ASSERT_EQ(notes.size(), 1u);
  EXPECT_EQ(notes[0].find("FXA"), std::string::npos);
  EXPECT_NE(notes[0].find("Steam Ctrl (BT)"), std::string::npos);
  EXPECT_NE(notes[0].find("28de:1303"), std::string::npos);
}
