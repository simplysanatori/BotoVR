// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <gtest/gtest.h>

#include "Common/VR/PadFilter.h"
#include "VideoCommon/VR/ControllerScheme.h"

using VR::ControllerScheme;
using VR::ControllerSchemeAdapter;
using Controllers = ControllerSchemeAdapter::Controllers;

namespace
{
constexpr s64 MS = 1'000'000;

Controllers Apply(ControllerSchemeAdapter& adapter, ControllerScheme scheme, Controllers c,
                  s64 now = 0, bool menu_open = false)
{
  adapter.Apply(scheme, &c, now, menu_open);
  return c;
}
}  // namespace

TEST(VRControllerScheme, Profiles)
{
  EXPECT_EQ(VR::SchemeForProfile(""), ControllerScheme::Frame);
  EXPECT_EQ(VR::SchemeForProfile("/interaction_profiles/valve/frame_controller_valve"),
            ControllerScheme::Frame);
  EXPECT_EQ(VR::SchemeForProfile("/interaction_profiles/oculus/touch_controller"),
            ControllerScheme::Touch);
  EXPECT_EQ(VR::SchemeForProfile("/interaction_profiles/meta/touch_controller_plus"),
            ControllerScheme::Touch);
  EXPECT_EQ(VR::SchemeForProfile("/interaction_profiles/htc/vive_focus3_controller"),
            ControllerScheme::Focus3);
  EXPECT_EQ(VR::SchemeForProfile("/interaction_profiles/valve/index_controller"),
            ControllerScheme::Index);
  EXPECT_EQ(VR::SchemeForProfile("/interaction_profiles/khr/simple_controller"),
            ControllerScheme::Touch);
}

TEST(VRControllerScheme, FrameUntouched)
{
  ControllerSchemeAdapter adapter;
  Controllers c{};
  c[0].primary_button = true;
  c[0].squeeze_button = true;
  c[0].squeeze_value = 0.8f;
  c[0].thumbstick_button = true;
  c[1].menu_button = true;
  c[1].system_button = true;
  const Controllers out = Apply(adapter, ControllerScheme::Frame, c);
  EXPECT_TRUE(out[0].primary_button);
  EXPECT_TRUE(out[0].squeeze_button);
  EXPECT_EQ(out[0].squeeze_value, 0.8f);
  EXPECT_TRUE(out[0].thumbstick_button);
  EXPECT_TRUE(out[1].menu_button);
  EXPECT_TRUE(out[1].system_button);
}

TEST(VRControllerScheme, TouchButtons)
{
  ControllerSchemeAdapter adapter;
  Controllers c{};
  c[0].primary_button = true;    // X
  c[0].secondary_button = true;  // Y
  c[0].menu_button = true;
  c[1].primary_button = true;  // A
  c[1].system_button = true;   // the headset's
  c[0].squeeze_button = true;
  c[0].squeeze_value = 1.0f;
  const Controllers out = Apply(adapter, ControllerScheme::Touch, c);
  EXPECT_TRUE(out[1].frame_x_button);
  EXPECT_TRUE(out[1].frame_y_button);
  EXPECT_TRUE(out[1].primary_button);
  EXPECT_FALSE(out[0].primary_button);
  EXPECT_FALSE(out[0].secondary_button);
  EXPECT_TRUE(out[1].menu_button);
  EXPECT_FALSE(out[0].menu_button);
  EXPECT_FALSE(out[1].system_button);
  EXPECT_TRUE(out[0].bumper_button);
  EXPECT_FALSE(out[0].squeeze_button);
  EXPECT_EQ(out[0].squeeze_value, 0.0f);
}

TEST(VRControllerScheme, RightTapIsAShortView)
{
  ControllerSchemeAdapter adapter;
  Controllers c{};
  c[1].thumbstick_button = true;
  Controllers out = Apply(adapter, ControllerScheme::Focus3, c, 0);
  // Down: a click for PadFilter's hold, no View yet.
  EXPECT_TRUE(out[1].thumbstick_button);
  EXPECT_FALSE(out[0].view_button);
  c[1].thumbstick_button = false;
  out = Apply(adapter, ControllerScheme::Focus3, c, 200 * MS);
  EXPECT_TRUE(out[0].view_button);
  out = Apply(adapter, ControllerScheme::Focus3, c, 300 * MS);
  EXPECT_FALSE(out[0].view_button);
}

TEST(VRControllerScheme, RightHoldIsNotView)
{
  ControllerSchemeAdapter adapter;
  Controllers c{};
  c[1].thumbstick_button = true;
  Apply(adapter, ControllerScheme::Touch, c, 0);
  Controllers out = Apply(adapter, ControllerScheme::Touch, c, 1200 * MS);
  EXPECT_TRUE(out[1].thumbstick_button);
  c[1].thumbstick_button = false;
  out = Apply(adapter, ControllerScheme::Touch, c, 1300 * MS);
  EXPECT_FALSE(out[0].view_button);
}

TEST(VRControllerScheme, LeftTapTogglesDpad)
{
  ControllerSchemeAdapter adapter;
  Controllers c{};
  c[0].thumbstick_x = 0.9f;
  Controllers out = Apply(adapter, ControllerScheme::Touch, c);
  EXPECT_FALSE(out[0].dpad_right);
  EXPECT_EQ(out[0].thumbstick_x, 0.9f);

  c[0].thumbstick_button = true;
  Apply(adapter, ControllerScheme::Touch, c, 0);
  c[0].thumbstick_button = false;
  out = Apply(adapter, ControllerScheme::Touch, c, 100 * MS);
  EXPECT_TRUE(adapter.IsStickDpad());
  EXPECT_TRUE(out[0].dpad_right);
  EXPECT_EQ(out[0].thumbstick_x, 0.0f);

  c[0].thumbstick_x = 0.3f;
  c[0].thumbstick_y = -0.7f;
  out = Apply(adapter, ControllerScheme::Touch, c, 200 * MS);
  EXPECT_TRUE(out[0].dpad_down);
  EXPECT_FALSE(out[0].dpad_right);

  c[0].thumbstick_button = true;
  Apply(adapter, ControllerScheme::Touch, c, 300 * MS);
  c[0].thumbstick_button = false;
  out = Apply(adapter, ControllerScheme::Touch, c, 400 * MS);
  EXPECT_FALSE(adapter.IsStickDpad());
  EXPECT_FALSE(out[0].dpad_down);
  EXPECT_EQ(out[0].thumbstick_y, -0.7f);
}

TEST(VRControllerScheme, LeftHoldLeavesDpad)
{
  ControllerSchemeAdapter adapter;
  Controllers c{};
  c[0].thumbstick_button = true;
  Apply(adapter, ControllerScheme::Touch, c, 0);
  Apply(adapter, ControllerScheme::Touch, c, 1100 * MS);
  c[0].thumbstick_button = false;
  Apply(adapter, ControllerScheme::Touch, c, 1200 * MS);
  EXPECT_FALSE(adapter.IsStickDpad());
}

TEST(VRControllerScheme, BothClicksAreMenu)
{
  ControllerSchemeAdapter adapter;
  Controllers c{};
  c[0].thumbstick_button = true;
  Apply(adapter, ControllerScheme::Index, c, 0);
  c[1].thumbstick_button = true;
  Controllers out = Apply(adapter, ControllerScheme::Index, c, 10 * MS);
  EXPECT_TRUE(out[1].menu_button);
  EXPECT_FALSE(out[0].thumbstick_button);
  EXPECT_FALSE(out[1].thumbstick_button);

  // Let go one by one: no View, no D-Pad.
  c[0].thumbstick_button = false;
  out = Apply(adapter, ControllerScheme::Index, c, 100 * MS);
  EXPECT_FALSE(out[1].menu_button);
  EXPECT_FALSE(out[1].thumbstick_button);
  c[1].thumbstick_button = false;
  out = Apply(adapter, ControllerScheme::Index, c, 200 * MS);
  EXPECT_FALSE(out[0].view_button);
  EXPECT_FALSE(adapter.IsStickDpad());
}

TEST(VRControllerScheme, GripsAreGripsInTheMenu)
{
  ControllerSchemeAdapter adapter;
  Controllers c{};
  c[1].squeeze_button = true;
  c[1].squeeze_value = 0.9f;
  Controllers out = Apply(adapter, ControllerScheme::Touch, c, 0, true);
  EXPECT_FALSE(out[1].bumper_button);
  EXPECT_TRUE(out[1].squeeze_button);
  EXPECT_EQ(out[1].squeeze_value, 0.9f);

  out = Apply(adapter, ControllerScheme::Touch, c, 0, false);
  EXPECT_TRUE(out[1].bumper_button);
  EXPECT_FALSE(out[1].squeeze_button);
}

TEST(VRControllerScheme, ControllersSetting)
{
  EXPECT_EQ(VR::ChosenScheme(0, ControllerScheme::Index), ControllerScheme::Index);
  EXPECT_EQ(VR::ChosenScheme(1, ControllerScheme::Touch), ControllerScheme::Frame);
  EXPECT_EQ(VR::ChosenScheme(2, ControllerScheme::Frame), ControllerScheme::Touch);
  EXPECT_EQ(VR::ChosenScheme(3, ControllerScheme::Touch), ControllerScheme::Index);
  EXPECT_EQ(VR::ChosenScheme(4, ControllerScheme::Touch), ControllerScheme::Focus3);
  EXPECT_EQ(VR::ChosenScheme(9, ControllerScheme::Focus3), ControllerScheme::Focus3);
}

TEST(VRControllerScheme, RightMenuKept)
{
  ControllerSchemeAdapter adapter;
  Controllers c{};
  c[1].menu_button = true;
  const Controllers out = Apply(adapter, ControllerScheme::Touch, c);
  EXPECT_TRUE(out[1].menu_button);
}

// PadFilter with the Menu combinations, as a Touch controller reaches it.
namespace
{
struct MenuChords
{
  VR::UI::PadFilter filter;
  ControllerSchemeAdapter adapter;
  Controllers raw{};
  ControllerScheme scheme;
  // As OpenXRManager::UpdateUI sets it for a controller that is not the Frame's.
  explicit MenuChords(ControllerScheme s = ControllerScheme::Touch) : scheme(s)
  {
    filter.SetMenuChords(true);
    filter.SetVrFlatChord(false);
  }
  VR::UI::PadEvents Step(s64 now, Controllers* out = nullptr)
  {
    Controllers c = raw;
    adapter.Apply(scheme, &c, now);
    const VR::UI::PadEvents events = filter.Update(&c, now, false, -1);
    if (out)
      *out = c;
    return events;
  }
};
}  // namespace

TEST(VRControllerScheme, MenuAndRightGripQuickSaves)
{
  MenuChords t;
  t.raw[0].menu_button = true;
  EXPECT_FALSE(t.Step(0).quick_save);
  t.raw[1].squeeze_button = true;
  Controllers out;
  EXPECT_FALSE(t.Step(100 * MS, &out).quick_save);
  EXPECT_FALSE(out[1].bumper_button);  // not the game's Z
  t.raw[1].squeeze_button = false;
  EXPECT_TRUE(t.Step(200 * MS).quick_save);
  // Menu let go: no Start, no VR menu.
  t.raw[0].menu_button = false;
  const VR::UI::PadEvents events = t.Step(300 * MS, &out);
  EXPECT_FALSE(events.open_menu);
  EXPECT_FALSE(out[1].menu_button);
  EXPECT_FALSE(t.Step(400 * MS, &out).open_menu);
  EXPECT_FALSE(out[1].menu_button);
}

TEST(VRControllerScheme, MenuAndLeftGripQuickLoads)
{
  MenuChords t;
  t.raw[0].menu_button = true;
  t.Step(0);
  t.raw[0].squeeze_button = true;
  EXPECT_FALSE(t.Step(100 * MS).quick_load);
  EXPECT_FALSE(t.Step(400 * MS).quick_load);
  EXPECT_TRUE(t.Step(650 * MS).quick_load);
  EXPECT_FALSE(t.Step(1500 * MS).open_menu);
}

TEST(VRControllerScheme, MenuAndRightTriggerFastForwards)
{
  MenuChords t;
  t.raw[0].menu_button = true;
  t.Step(0);
  t.raw[1].trigger_value = 1.0f;
  EXPECT_FALSE(t.Step(100 * MS).fast_forward);
  t.raw[1].trigger_value = 0.0f;
  EXPECT_TRUE(t.Step(200 * MS).fast_forward);
}

TEST(VRControllerScheme, MenuHeldStillOpensTheMenu)
{
  MenuChords t;
  t.raw[0].menu_button = true;
  t.Step(0);
  t.Step(500 * MS);
  EXPECT_TRUE(t.Step(1100 * MS).open_menu);
}

TEST(VRControllerScheme, GripBeforeMenuIsTheGames)
{
  MenuChords t;
  t.raw[1].squeeze_button = true;
  Controllers out;
  t.Step(0, &out);
  EXPECT_TRUE(out[1].bumper_button);
  t.raw[0].menu_button = true;
  t.Step(100 * MS);
  t.raw[1].squeeze_button = false;
  EXPECT_FALSE(t.Step(200 * MS).quick_save);
}

TEST(VRControllerScheme, MenuChordsOffIsTheFrame)
{
  VR::UI::PadFilter filter;
  Controllers c{};
  c[1].menu_button = true;
  c[1].bumper_button = true;
  filter.Update(&c, 0, false, -1);
  c = {};
  c[1].menu_button = true;
  const VR::UI::PadEvents events = filter.Update(&c, 100 * MS, false, -1);
  EXPECT_FALSE(events.quick_save);
}

// A short Menu press is the game's Start (a pulse after it is let go), on every scheme.
namespace
{
void ExpectStartPulse(MenuChords& t, s64 released)
{
  Controllers out;
  EXPECT_TRUE(t.Step(released, &out).open_menu == false);
  EXPECT_TRUE(out[1].menu_button);
  t.Step(released + 50 * MS, &out);
  EXPECT_TRUE(out[1].menu_button);
  EXPECT_FALSE(t.Step(released + 200 * MS, &out).open_menu);
  EXPECT_FALSE(out[1].menu_button);
}
}  // namespace

TEST(VRControllerScheme, ShortMenuIsStartOnTouch)
{
  MenuChords t(ControllerScheme::Touch);
  t.raw[0].menu_button = true;
  Controllers out;
  t.Step(0, &out);
  EXPECT_FALSE(out[1].menu_button);  // not yet: it may be a combination or the VR menu
  t.Step(100 * MS);
  t.raw[0].menu_button = false;
  ExpectStartPulse(t, 150 * MS);
}

TEST(VRControllerScheme, ShortMenuIsStartOnFocus3)
{
  MenuChords t(ControllerScheme::Focus3);
  t.raw[0].menu_button = true;
  t.Step(0);
  t.Step(100 * MS);
  t.raw[0].menu_button = false;
  ExpectStartPulse(t, 150 * MS);
}

TEST(VRControllerScheme, ShortBothClicksAreStartOnIndex)
{
  MenuChords t(ControllerScheme::Index);
  t.raw[0].thumbstick_button = true;
  t.raw[1].thumbstick_button = true;
  Controllers out;
  t.Step(0, &out);
  EXPECT_FALSE(out[0].thumbstick_button);
  EXPECT_FALSE(out[1].thumbstick_button);
  t.Step(100 * MS);
  t.raw[0].thumbstick_button = false;
  t.raw[1].thumbstick_button = false;
  ExpectStartPulse(t, 150 * MS);
  // Neither the View tap nor the D-Pad came of it.
  EXPECT_FALSE(t.adapter.IsStickDpad());
  t.Step(400 * MS, &out);
  EXPECT_FALSE(out[0].view_button);
}

TEST(VRControllerScheme, LongMenuIsTheGamesStartThenTheVRMenu)
{
  // Held past 300 ms the game has Start while it is held; at 1 s the VR menu takes it.
  for (const ControllerScheme scheme : {ControllerScheme::Touch, ControllerScheme::Focus3})
  {
    MenuChords t(scheme);
    t.raw[0].menu_button = true;
    Controllers out;
    t.Step(0);
    t.Step(400 * MS, &out);
    EXPECT_TRUE(out[1].menu_button);
    EXPECT_TRUE(t.Step(1100 * MS, &out).open_menu);
    EXPECT_FALSE(out[1].menu_button);
  }
}
