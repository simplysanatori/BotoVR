// Copyright 2026 Boto VR contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#ifdef ENABLE_VR

#include "Common/VR/GamepadMerge.h"

#include <algorithm>
#include <cmath>
#include <cctype>
#include <sstream>
#include <utility>

#include <fmt/format.h>

namespace Common::VR
{
namespace
{
// A stick or a trigger of the VR controllers rests within this: an unknown pad's counts then.
constexpr float REST = 0.2f;
constexpr float TRIGGER_ON = 0.55f;

enum Bit : u32
{
  A = 1u << 0,
  B = 1u << 1,
  X = 1u << 2,
  Y = 1u << 3,
  Menu = 1u << 4,
  View = 1u << 5,
  System = 1u << 6,
  LeftBumper = 1u << 7,
  RightBumper = 1u << 8,
  LeftTrigger = 1u << 9,
  RightTrigger = 1u << 10,
  LeftStick = 1u << 11,
  RightStick = 1u << 12,
  Up = 1u << 13,
  Down = 1u << 14,
  Left = 1u << 15,
  Right = 1u << 16,
};

float Length(float x, float y)
{
  return std::hypot(x, y);
}

// The name without what looks like a serial number or an address.
std::string GetPublicName(const std::string& name)
{
  std::istringstream words(name);
  std::string out;
  for (std::string word; words >> word;)
  {
    const auto digits = std::count_if(word.begin(), word.end(),
                                      [](unsigned char c) { return std::isdigit(c) != 0; });
    if (word.size() >= 8 && digits >= 3)
      continue;
    out += (out.empty() ? "" : " ") + word;
  }
  return out;
}

const char* Describe(GamepadKind kind)
{
  switch (kind)
  {
  case GamepadKind::OwnControllers:
    return "the VR controllers' own pad, left out";
  case GamepadKind::Gamepad:
    return "a gamepad, plays as the VR controllers";
  default:
    return "a Steam Input pad of an unknown controller, watched";
  }
}
}  // namespace

bool IsValveGamepad(u16 vendor, u16 product)
{
  if (vendor != VALVE_VENDOR)
    return false;
  switch (product)
  {
  case 0x1102:  // Steam Controller, wired
  case 0x1105:  // Steam Controller, Bluetooth
  case 0x1106:
  case 0x1142:  // Steam Controller's dongle
  case 0x1201:  // Steam Controller V2
  case 0x1202:
  case 0x1205:  // Steam Deck
  case 0x1302:  // Steam Controller (2026)
  case 0x1303:  // its Bluetooth
  case 0x1304:  // its dongles
  case 0x1305:
    return true;
  default:
    return false;
  }
}

GamepadKind ClassifyGamepad(const GamepadState& pad)
{
  if (pad.vendor == VALVE_VENDOR)
  {
    if (IsValveGamepad(pad.vendor, pad.product))
      return GamepadKind::Gamepad;
    return pad.product == STEAM_VIRTUAL_PRODUCT ? GamepadKind::Unknown :
                                                  GamepadKind::OwnControllers;
  }
  if (pad.steam_virtual && pad.vendor == 0 && pad.product == 0)
    return GamepadKind::Unknown;
  return GamepadKind::Gamepad;
}

u32 GetButtonBits(const std::array<OpenXRControllerState, 2>& controllers)
{
  const OpenXRControllerState& l = controllers[0];
  const OpenXRControllerState& r = controllers[1];
  u32 bits = 0;
  const auto set = [&bits](bool down, u32 bit) {
    if (down)
      bits |= bit;
  };
  set(r.primary_button, A);
  set(r.secondary_button, B);
  set(r.frame_x_button || l.primary_button, X);
  set(r.frame_y_button || l.secondary_button, Y);
  set(l.menu_button || r.menu_button, Menu);
  set(l.view_button || r.view_button, View);
  set(l.system_button || r.system_button, System);
  set(l.bumper_button, LeftBumper);
  set(r.bumper_button, RightBumper);
  set(l.trigger_button || l.trigger_value > TRIGGER_ON, LeftTrigger);
  set(r.trigger_button || r.trigger_value > TRIGGER_ON, RightTrigger);
  set(l.thumbstick_button, LeftStick);
  set(r.thumbstick_button, RightStick);
  set(l.dpad_up || r.dpad_up, Up);
  set(l.dpad_down || r.dpad_down, Down);
  set(l.dpad_left || r.dpad_left, Left);
  set(l.dpad_right || r.dpad_right, Right);
  return bits;
}

void KeepButtonBits(std::array<OpenXRControllerState, 2>* controllers, u32 bits)
{
  OpenXRControllerState& l = (*controllers)[0];
  OpenXRControllerState& r = (*controllers)[1];
  const auto keep = [bits](u32 bit) { return (bits & bit) != 0; };
  r.primary_button &= keep(A);
  r.secondary_button &= keep(B);
  r.frame_x_button &= keep(X);
  l.primary_button &= keep(X);
  r.frame_y_button &= keep(Y);
  l.secondary_button &= keep(Y);
  l.menu_button &= keep(Menu);
  r.menu_button &= keep(Menu);
  l.view_button &= keep(View);
  r.view_button &= keep(View);
  l.system_button &= keep(System);
  r.system_button &= keep(System);
  l.bumper_button &= keep(LeftBumper);
  r.bumper_button &= keep(RightBumper);
  if (!keep(LeftTrigger))
  {
    l.trigger_button = false;
    l.trigger_value = std::min(l.trigger_value, TRIGGER_ON);
  }
  if (!keep(RightTrigger))
  {
    r.trigger_button = false;
    r.trigger_value = std::min(r.trigger_value, TRIGGER_ON);
  }
  l.thumbstick_button &= keep(LeftStick);
  r.thumbstick_button &= keep(RightStick);
  for (OpenXRControllerState* const c : {&l, &r})
  {
    c->dpad_up &= keep(Up);
    c->dpad_down &= keep(Down);
    c->dpad_left &= keep(Left);
    c->dpad_right &= keep(Right);
  }
}

u32 EchoGuard::Filter(u32 own, u32 pad, bool own_connected, s64 now_ns)
{
  // 0 is "none" in the tables.
  now_ns = std::max<s64>(now_ns, 1);
  const u32 own_pressed = own & ~m_own_before;
  const u32 pad_pressed = pad & ~m_pad_before;
  const u32 pad_released = ~pad & m_pad_before;
  m_own_before = own;
  m_pad_before = pad;
  if (m_verdict == Verdict::Gamepad)
    return pad;
  if (m_verdict == Verdict::Echo)
    return 0;

  for (int i = 0; i < BITS; ++i)
  {
    const u32 bit = 1u << i;
    if (own_pressed & bit)
    {
      m_own_down_ns[i] = now_ns;
      if (m_pending_ns[i] != 0)
      {
        m_pending_ns[i] = 0;
        ++m_coincident;
      }
    }
    if (pad_pressed & bit)
    {
      if (!own_connected)
      {
        // Nothing to be the echo of.
        ++m_independent;
        m_passing |= bit;
      }
      else if (m_own_down_ns[i] != 0 && now_ns - m_own_down_ns[i] <= WINDOW_NS)
      {
        ++m_coincident;
      }
      else
      {
        m_pending_ns[i] = now_ns;
      }
    }
    if (m_pending_ns[i] != 0 && ((pad_released & bit) || now_ns - m_pending_ns[i] >= WINDOW_NS))
    {
      // On its own. One let go within the window is counted and lost.
      m_pending_ns[i] = 0;
      ++m_independent;
      if (pad & bit)
        m_passing |= bit;
    }
  }
  m_passing &= pad;

  if (m_independent >= VERDICT_PRESSES)
  {
    m_verdict = Verdict::Gamepad;
    return pad;
  }
  if (m_coincident >= VERDICT_PRESSES && m_independent == 0)
  {
    m_verdict = Verdict::Echo;
    return 0;
  }
  return m_passing;
}

std::vector<int> GamepadMerger::Merge(std::array<OpenXRControllerState, 2>* controllers,
                                      const std::vector<GamepadState>& pads, s64 now_ns)
{
  // The VR controllers' own, before any pad is in.
  const std::array<OpenXRControllerState, 2> own = *controllers;
  const u32 own_bits = GetButtonBits(own);
  const bool own_connected = own[0].connected || own[1].connected;

  for (auto it = m_entries.begin(); it != m_entries.end();)
  {
    const bool here = std::any_of(pads.begin(), pads.end(),
                                  [&](const GamepadState& pad) { return pad.id == it->first; });
    if (!here)
    {
      m_notes.push_back(fmt::format("Gamepad {} is gone.", it->second.label));
      it = m_entries.erase(it);
    }
    else
    {
      ++it;
    }
  }

  std::vector<int> playing;
  for (const GamepadState& pad : pads)
  {
    auto [it, added] = m_entries.try_emplace(pad.id);
    Entry& entry = it->second;
    if (added)
    {
      entry.kind = ClassifyGamepad(pad);
      entry.label = fmt::format("'{}' ({:04x}:{:04x}{})", GetPublicName(pad.name), pad.vendor,
                                pad.product, pad.steam_virtual ? ", Steam Input" : "");
      m_notes.push_back(fmt::format("Gamepad {}: {}.", entry.label, Describe(entry.kind)));
    }
    if (entry.kind == GamepadKind::OwnControllers)
      continue;

    std::array<OpenXRControllerState, 2> in = pad.controllers;
    bool known = entry.kind == GamepadKind::Gamepad;
    if (!known)
    {
      const u32 allowed =
          entry.guard.Filter(own_bits, GetButtonBits(in), own_connected, now_ns);
      const EchoGuard::Verdict verdict = entry.guard.GetVerdict();
      if (verdict != entry.noted)
      {
        entry.noted = verdict;
        m_notes.push_back(fmt::format("Gamepad {} is {}.", entry.label,
                                      verdict == EchoGuard::Verdict::Echo ?
                                          "the VR controllers' own pad, left out" :
                                          "a gamepad, plays as the VR controllers"));
      }
      if (verdict == EchoGuard::Verdict::Echo)
        continue;
      known = verdict == EchoGuard::Verdict::Gamepad;
      if (!known)
        KeepButtonBits(&in, allowed);
    }
    playing.push_back(pad.id);
    const bool busy = GetButtonBits(in) != 0 ||
                      Length(in[0].thumbstick_x, in[0].thumbstick_y) > REST ||
                      Length(in[1].thumbstick_x, in[1].thumbstick_y) > REST ||
                      in[0].trigger_value > REST || in[1].trigger_value > REST;
    if (busy)
      entry.used_ns = std::max<s64>(now_ns, 1);

    for (std::size_t hand = 0; hand < 2; ++hand)
    {
      const OpenXRControllerState& p = in[hand];
      OpenXRControllerState& c = (*controllers)[hand];
      c.primary_button |= p.primary_button;
      c.secondary_button |= p.secondary_button;
      c.frame_x_button |= p.frame_x_button;
      c.frame_y_button |= p.frame_y_button;
      c.menu_button |= p.menu_button;
      c.system_button |= p.system_button;
      c.view_button |= p.view_button;
      c.bumper_button |= p.bumper_button;
      c.dpad_up |= p.dpad_up;
      c.dpad_down |= p.dpad_down;
      c.dpad_left |= p.dpad_left;
      c.dpad_right |= p.dpad_right;
      c.thumbstick_button |= p.thumbstick_button;
      // An unknown pad's sticks and triggers only count while the VR controllers' rest: an echo
      // has theirs.
      if (known || own[hand].trigger_value < REST)
      {
        c.trigger_button |= p.trigger_button;
        c.trigger_value = std::max(c.trigger_value, p.trigger_value);
      }
      if ((known || Length(own[hand].thumbstick_x, own[hand].thumbstick_y) < REST) &&
          Length(p.thumbstick_x, p.thumbstick_y) > Length(c.thumbstick_x, c.thumbstick_y))
      {
        c.thumbstick_x = p.thumbstick_x;
        c.thumbstick_y = p.thumbstick_y;
      }
    }
  }
  return playing;
}

std::vector<int> GamepadMerger::GetInHand(s64 now_ns) const
{
  std::vector<int> ids;
  for (const auto& [id, entry] : m_entries)
  {
    if (entry.used_ns != 0 && now_ns - entry.used_ns <= IN_HAND_NS)
      ids.push_back(id);
  }
  return ids;
}

std::vector<std::string> GamepadMerger::TakeNotes()
{
  return std::exchange(m_notes, {});
}
}  // namespace Common::VR

#endif  // ENABLE_VR
