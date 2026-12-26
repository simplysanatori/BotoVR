// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#ifdef ENABLE_VR

#include <array>
#include <cstdint>

#include "Common/CommonTypes.h"
#include "Common/VR/ChordLatch.h"
#include "Common/VR/OpenXRInputState.h"

// The VR controls that are the same in every game (Azahar for Frame's), taken out of the
// controllers before the game sees them:
//
//   Menu tapped: the game's button. Held 1 s: the VR menu.
//   View tapped: the game's button. Held 1.5 s: stop the game (in the VR menu too).
//   View + Right Bumper, let go: Quick Save. View + Left Bumper held half a second: Quick Load.
//   View + Right Trigger, let go: Fast Forward on or off.
//   Both bumpers, then View and Menu: VR or Flat (the Frame's controllers only; ChordLatch.h).
//   L3 held 1 s: Immersive Mode on or off, unless SetL3SwitchesDisplay(false).
//   R3 held 1 s: reset the screen.
//
// A control that did one of these, or was down when the menu closed, stays away from the game
// until it is let go. No OpenXR here (unit tested). In Flat the ones of View are read the same way,
// from the gamepad that Steam Input makes of the controllers (FlatShortcuts.h).
namespace VR::UI
{
using Controllers = std::array<Common::VR::OpenXRControllerState, 2>;

struct PadEvents
{
  bool open_menu = false;
  bool stop = false;
  bool quick_save = false;
  bool quick_load = false;
  bool reset_screen = false;
  bool fast_forward = false;
  bool switch_mode = false;
  // The VR / Flat chord.
  bool vr_flat = false;
  // View is held, more than half way to the stop.
  bool stopping = false;
};

class PadFilter
{
public:
  static constexpr s64 MENU_TAP_NS = 300'000'000;
  static constexpr s64 MENU_HOLD_NS = 1'000'000'000;
  static constexpr s64 VIEW_TAP_NS = 500'000'000;
  static constexpr s64 STOP_NS = 1'500'000'000;
  static constexpr s64 QUICK_LOAD_NS = 500'000'000;
  static constexpr s64 STICK_HOLD_NS = 1'000'000'000;
  // A tap reaches the game as a press this long: three frames of a 30 fps game.
  static constexpr s64 PULSE_NS = 100'000'000;
  static constexpr float TRIGGER_ON = 0.55f;
  static constexpr float TRIGGER_OFF = 0.40f;

  // One frame. `controllers` comes in as read and goes out as the game may see it. `blocked`: the
  // VR menu has the controllers and the game gets nothing. `grab_hand`: that hand holds the
  // screen (-1: neither), and its grip and stick, and the D-Pad, stay away from the game.
  // `stats_hand`: that hand holds the stats, and its grip and stick do. `scale_hand`: the same for
  // the hand whose grip and stick change World Scale in Immersive. `touch_hand`: that hand's trigger
  // touches the Secondary Screen, and stays away from the game.
  PadEvents Update(Controllers* controllers, s64 now_ns, bool blocked, int grab_hand,
                   int stats_hand = -1, int scale_hand = -1, int touch_hand = -1);

  // The session lost focus: nothing held counts any more.
  void Reset();

  // The VR / Flat chord. On for the Frame's controllers; off where they are made from other ones,
  // and in Flat's shortcuts (VRModeSwitch reads it there). Kept by Reset.
  void SetVrFlatChord(bool on) { m_vr_flat_chord = on; }

  // Controllers without View (ControllerScheme.h): the View combinations are on Menu as well,
  // Quick Save, Quick Load and Fast Forward with the grips (as the bumpers) and the right trigger.
  // A Menu that did one of these is neither Start nor the VR menu. Off: as above. Kept by Reset.
  void SetMenuChords(bool on) { m_menu_chords = on; }

  // L3 held 1 s: Immersive Mode on or off (L3 Switches Immersive Mode). Off: the hold does nothing
  // and the game keeps the click. Kept by Reset.
  void SetL3SwitchesDisplay(bool on) { m_l3_switches_display = on; }

private:
  static constexpr std::size_t NUM_BUTTONS = 15;

  enum class MenuState
  {
    Idle,
    Waiting,
    Passing,
    Done,
  };

  void Swallow(Controllers* controllers, const Controllers& raw);
  void SwallowHeld(const Controllers& controllers);
  static bool IsChordForming(const Controllers& raw);
  // True once, as the VR / Flat chord is made.
  bool UpdateChord(const Controllers& raw, s64 now_ns);
  void UpdateMenuChords(const Controllers& raw, s64 now_ns, PadEvents* events);

  MenuState m_menu = MenuState::Idle;
  s64 m_menu_since = 0;
  s64 m_menu_pulse_until = 0;
  bool m_menu_cancelled = false;

  bool m_view_down = false;
  bool m_view_used = false;
  bool m_view_cancelled = false;
  s64 m_view_since = 0;
  s64 m_view_pulse_until = 0;
  bool m_right_bumper_down = false;
  bool m_left_bumper_down = false;
  bool m_left_bumper_done = false;
  bool m_right_bumper_ignored = false;
  bool m_left_bumper_ignored = false;
  bool m_right_trigger_ignored = false;
  s64 m_left_bumper_since = 0;
  bool m_right_trigger_down = false;
  bool m_vr_flat_chord = true;
  bool m_l3_switches_display = true;
  Common::VR::ChordLatch m_chord;

  // L3, R3.
  struct StickHold
  {
    bool down = false;
    bool done = false;
    bool ignored = false;
    s64 since = 0;
  };
  std::array<StickHold, 2> m_stick_holds{};

  bool m_blocked = false;

  // Menu with the bumpers or the right trigger (SetMenuChords).
  struct MenuChords
  {
    bool down = false;
    bool used = false;
    bool right_bumper_down = false;
    bool left_bumper_down = false;
    bool left_bumper_done = false;
    bool right_trigger_down = false;
    bool right_bumper_ignored = false;
    bool left_bumper_ignored = false;
    bool right_trigger_ignored = false;
    s64 left_bumper_since = 0;
  };
  bool m_menu_chords = false;
  MenuChords m_chords;

  // Away from the game until let go.
  std::array<std::array<bool, NUM_BUTTONS>, 2> m_swallowed{};
  std::array<bool, 2> m_stick_swallowed{};
};
}  // namespace VR::UI

#endif  // ENABLE_VR
