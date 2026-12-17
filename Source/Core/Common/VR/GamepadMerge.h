// Copyright 2026 Boto VR contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#ifdef ENABLE_VR

#include <array>
#include <map>
#include <string>
#include <vector>

#include "Common/CommonTypes.h"
#include "Common/VR/OpenXRInputState.h"

// Gamepads in VR (a Steam Controller, an Xbox or PlayStation pad, an 8BitDo...): each plays as
// the VR controllers do, button for button by position, so the controls profile, the per-game
// ones and Edit Controls are theirs too. Their buttons are ORed with the VR controllers', the
// stick pushed further wins, before the VR menu takes its controls. Not the back paddles: as the
// grips they would move the screen, with a pose a gamepad does not have. No OpenXR and no SDL here
// (unit tested).
namespace Common::VR
{
enum class GamepadKind
{
  // The VR controllers themselves, as Steam Input shows them: never merged.
  OwnControllers,
  Gamepad,
  // A Steam Input pad with no word of what is behind it: EchoGuard tells.
  Unknown,
};

constexpr u16 VALVE_VENDOR = 0x28de;
constexpr u16 STEAM_VIRTUAL_PRODUCT = 0x11ff;

// Valve's gamepads: the Steam Controller, its dongle, the Steam Deck, the Steam Controller (2026).
bool IsValveGamepad(u16 vendor, u16 product);
GamepadKind ClassifyGamepad(const GamepadState& pad);

// The controls of a pair of controllers as bits: what an echo is compared by.
u32 GetButtonBits(const std::array<OpenXRControllerState, 2>& controllers);
void KeepButtonBits(std::array<OpenXRControllerState, 2>* controllers, u32 bits);

// Under Steam Input the VR controllers may also show up as a gamepad, which presses the same
// buttons at the same moments. While a pad is not known to be a real one, a press it makes
// together with the VR controllers' press of the same button is kept back; after three presses
// that all came with theirs it is an echo and never plays; after three on its own it is a gamepad.
class EchoGuard
{
public:
  // A press this close to the VR controllers' (either side) is the same press.
  static constexpr s64 WINDOW_NS = 80'000'000;
  static constexpr int VERDICT_PRESSES = 3;

  enum class Verdict
  {
    Unknown,
    Gamepad,
    Echo,
  };

  // The pad's buttons that may play now. own: the VR controllers' (as read, before the VR menu
  // takes any); own_connected: one of them is.
  u32 Filter(u32 own, u32 pad, bool own_connected, s64 now_ns);
  Verdict GetVerdict() const { return m_verdict; }

private:
  static constexpr int BITS = 32;

  Verdict m_verdict = Verdict::Unknown;
  int m_coincident = 0;
  int m_independent = 0;
  u32 m_own_before = 0;
  u32 m_pad_before = 0;
  u32 m_passing = 0;
  std::array<s64, BITS> m_own_down_ns{};  // the VR controllers' last press, 0 none
  std::array<s64, BITS> m_pending_ns{};   // a pad's press that waits, 0 none
};

class GamepadMerger
{
public:
  // Adds what the gamepads press to the VR controllers'. Returns the pads that play (their ids).
  std::vector<int> Merge(std::array<OpenXRControllerState, 2>* controllers,
                         const std::vector<GamepadState>& pads, s64 now_ns);
  // The pads that play and were used within the last minute: these rumble. One lying on the desk
  // does not.
  static constexpr s64 IN_HAND_NS = 60'000'000'000;
  std::vector<int> GetInHand(s64 now_ns) const;
  // What changed since the last call, for the log: a line per gamepad that came, went or was
  // told apart.
  std::vector<std::string> TakeNotes();

private:
  struct Entry
  {
    GamepadKind kind = GamepadKind::Unknown;
    EchoGuard guard;
    EchoGuard::Verdict noted = EchoGuard::Verdict::Unknown;
    std::string label;
    s64 used_ns = 0;  // the last time something of it was down, 0 never
  };

  std::map<int, Entry> m_entries;
  std::vector<std::string> m_notes;
};
}  // namespace Common::VR

#endif  // ENABLE_VR
