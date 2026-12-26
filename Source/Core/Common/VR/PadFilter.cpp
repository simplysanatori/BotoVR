// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#ifdef ENABLE_VR

#include "Common/VR/PadFilter.h"

#include <algorithm>
#include <cmath>

namespace VR::UI
{
namespace
{
using State = Common::VR::OpenXRControllerState;

constexpr std::size_t LEFT = 0;
constexpr std::size_t RIGHT = 1;

enum ButtonIndex : std::size_t
{
  A,
  B,
  X,
  Y,
  MENU,
  SYSTEM,
  VIEW,
  BUMPER,
  DPAD_UP,
  DPAD_DOWN,
  DPAD_LEFT,
  DPAD_RIGHT,
  TRIGGER,
  GRIP,
  STICK,
};

constexpr std::array<bool State::*, 15> BUTTONS{
    &State::primary_button,   &State::secondary_button, &State::frame_x_button,
    &State::frame_y_button,   &State::menu_button,      &State::system_button,
    &State::view_button,      &State::bumper_button,    &State::dpad_up,
    &State::dpad_down,        &State::dpad_left,        &State::dpad_right,
    &State::trigger_button,   &State::squeeze_button,   &State::thumbstick_button,
};

// The trigger and the grip also count as down by their value: an analog binding sees that.
bool IsDown(const State& state, std::size_t button)
{
  if (button == TRIGGER)
    return state.trigger_button || state.trigger_value > 0.1f;
  if (button == GRIP)
    return state.squeeze_button || state.squeeze_value > 0.1f;
  return state.*BUTTONS[button];
}

void Clear(State* state, std::size_t button)
{
  state->*BUTTONS[button] = false;
  if (button == TRIGGER)
    state->trigger_value = 0.0f;
  if (button == GRIP)
  {
    state->squeeze_value = 0.0f;
    state->squeeze_force = 0.0f;
  }
}

float Deflection(const State& state)
{
  return std::max(std::abs(state.thumbstick_x), std::abs(state.thumbstick_y));
}

void ClearStick(State* state)
{
  state->thumbstick_x = 0.0f;
  state->thumbstick_y = 0.0f;
}
}  // namespace

static_assert(BUTTONS.size() == 15);

void PadFilter::Reset()
{
  const bool vr_flat_chord = m_vr_flat_chord;
  const bool menu_chords = m_menu_chords;
  const bool l3_switches_display = m_l3_switches_display;
  *this = PadFilter{};
  m_vr_flat_chord = vr_flat_chord;
  m_menu_chords = menu_chords;
  m_l3_switches_display = l3_switches_display;
}

// Both bumpers with View or Menu, or View and Menu: no other shortcut of the Frame's controllers has
// these together.
bool PadFilter::IsChordForming(const Controllers& raw)
{
  const bool bumpers = raw[LEFT].bumper_button && raw[RIGHT].bumper_button;
  const bool view = raw[LEFT].view_button || raw[RIGHT].view_button;
  const bool menu = raw[LEFT].menu_button || raw[RIGHT].menu_button;
  return (bumpers && (view || menu)) || (view && menu);
}

bool PadFilter::UpdateChord(const Controllers& raw, s64 now_ns)
{
  if (!m_vr_flat_chord)
    return false;
  const bool left = raw[LEFT].bumper_button, right = raw[RIGHT].bumper_button;
  const bool view = raw[LEFT].view_button || raw[RIGHT].view_button;
  const bool menu = raw[LEFT].menu_button || raw[RIGHT].menu_button;
  return m_chord.Update(left && right && view && menu, left || right || view || menu, now_ns);
}

void PadFilter::UpdateMenuChords(const Controllers& raw, s64 now_ns, PadEvents* events)
{
  MenuChords& c = m_chords;
  const bool menu = raw[LEFT].menu_button || raw[RIGHT].menu_button;
  const bool right_bumper_raw = raw[RIGHT].bumper_button;
  const bool left_bumper_raw = raw[LEFT].bumper_button;
  const bool right_trigger_raw = IsDown(raw[RIGHT], TRIGGER);
  if (menu && !c.down)
  {
    // What was down before Menu is the game's.
    c = {};
    c.right_bumper_ignored = right_bumper_raw;
    c.left_bumper_ignored = left_bumper_raw;
    c.right_trigger_ignored = right_trigger_raw;
  }
  c.down = menu;
  if (!menu)
  {
    c = {};
    return;
  }
  c.right_bumper_ignored = c.right_bumper_ignored && right_bumper_raw;
  c.left_bumper_ignored = c.left_bumper_ignored && left_bumper_raw;
  c.right_trigger_ignored = c.right_trigger_ignored && right_trigger_raw;
  const bool right_bumper = right_bumper_raw && !c.right_bumper_ignored;
  const bool left_bumper = left_bumper_raw && !c.left_bumper_ignored;
  const bool right_trigger = right_trigger_raw && !c.right_trigger_ignored;

  if (c.right_bumper_down && !right_bumper)
    events->quick_save = true;
  c.right_bumper_down = right_bumper;

  if (left_bumper && !c.left_bumper_down)
  {
    c.left_bumper_since = now_ns;
    c.left_bumper_done = false;
  }
  c.left_bumper_down = left_bumper;
  if (left_bumper && !c.left_bumper_done && now_ns - c.left_bumper_since >= QUICK_LOAD_NS)
  {
    c.left_bumper_done = true;
    events->quick_load = true;
  }

  const float trigger = raw[RIGHT].trigger_value;
  const bool pulled =
      right_trigger && (trigger > (c.right_trigger_down ? TRIGGER_OFF : TRIGGER_ON) ||
                        (raw[RIGHT].trigger_button && trigger <= 0.0f));
  if (c.right_trigger_down && !pulled)
    events->fast_forward = true;
  c.right_trigger_down = pulled;

  c.used |= right_bumper || left_bumper || pulled;
  if (c.used)
    m_menu = MenuState::Done;

  // Their own presses are for these, not the game.
  m_swallowed[RIGHT][BUMPER] |= right_bumper;
  m_swallowed[LEFT][BUMPER] |= left_bumper;
  m_swallowed[RIGHT][TRIGGER] |= right_trigger;
}

void PadFilter::SwallowHeld(const Controllers& controllers)
{
  for (std::size_t hand = 0; hand < controllers.size(); ++hand)
  {
    for (std::size_t button = 0; button < NUM_BUTTONS; ++button)
      m_swallowed[hand][button] |= IsDown(controllers[hand], button);
    m_stick_swallowed[hand] |= Deflection(controllers[hand]) > 0.3f;
  }
}

// Let go or not is as read (`raw`): this may have taken it out of `controllers` already.
void PadFilter::Swallow(Controllers* controllers, const Controllers& raw)
{
  for (std::size_t hand = 0; hand < controllers->size(); ++hand)
  {
    State& state = (*controllers)[hand];
    for (std::size_t button = 0; button < NUM_BUTTONS; ++button)
    {
      bool& swallowed = m_swallowed[hand][button];
      swallowed = swallowed && IsDown(raw[hand], button);
      if (swallowed)
        Clear(&state, button);
    }
    m_stick_swallowed[hand] = m_stick_swallowed[hand] && Deflection(raw[hand]) > 0.3f;
    if (m_stick_swallowed[hand])
      ClearStick(&state);
  }
}

PadEvents PadFilter::Update(Controllers* controllers, s64 now_ns, bool blocked, int grab_hand,
                            int stats_hand, int scale_hand, int touch_hand)
{
  PadEvents events;
  State& left = (*controllers)[LEFT];
  State& right = (*controllers)[RIGHT];

  if (blocked)
  {
    // What is down when the menu lets go of the controllers was meant for the menu.
    const Controllers raw = *controllers;
    // View stops the game from the menu too.
    const bool view = left.view_button || right.view_button;
    const bool counts = view && m_blocked && m_view_down;
    const bool used = counts && m_view_used;
    const s64 since = counts ? m_view_since : now_ns;
    // The VR / Flat chord works over the menu, and keeps its latch as the menu opens and closes.
    const Common::VR::ChordLatch chord = m_chord;
    Reset();
    m_chord = chord;
    m_blocked = true;
    m_view_down = view;
    m_view_since = since;
    m_view_used = used || IsChordForming(raw);
    events.vr_flat = UpdateChord(raw, now_ns);
    if (view && !m_view_used)
    {
      events.stop = now_ns - since >= STOP_NS;
      events.stopping = !events.stop && now_ns - since >= STOP_NS / 2;
      m_view_used = events.stop;
    }
    SwallowHeld(raw);
    for (State& state : *controllers)
    {
      for (std::size_t button = 0; button < NUM_BUTTONS; ++button)
        Clear(&state, button);
      ClearStick(&state);
      state.screen_hit = {};
    }
    return events;
  }
  // A View held since the menu is not a hold of its own.
  if (m_blocked && m_view_down)
    m_view_used = true;
  m_blocked = false;

  // Swallowed controls look let go to everything below, but for the View combinations, which
  // swallow their own.
  const Controllers raw = *controllers;
  Swallow(controllers, raw);

  // ---- Both bumpers, View and Menu: VR or Flat ----
  if (m_vr_flat_chord)
  {
    const bool any = raw[LEFT].bumper_button || raw[RIGHT].bumper_button ||
                     raw[LEFT].view_button || raw[RIGHT].view_button || raw[LEFT].menu_button ||
                     raw[RIGHT].menu_button;
    if (UpdateChord(raw, now_ns))
    {
      events.vr_flat = true;
      m_menu = MenuState::Idle;
      m_view_used = true;
    }
    // Latched: the four stay away from everything until let go.
    if (m_chord.Latched(any, now_ns))
    {
      for (const std::size_t hand : {LEFT, RIGHT})
      {
        for (const std::size_t button : {BUMPER, VIEW, MENU})
          m_swallowed[hand][button] |= IsDown(raw[hand], button);
      }
      Swallow(controllers, raw);
    }
  }

  if (m_menu_chords)
    UpdateMenuChords(raw, now_ns, &events);

  // ---- Menu ----
  const bool menu = right.menu_button || left.menu_button;
  const bool chord_forming = IsChordForming(raw);
  // The game keeps its Menu, but the VR menu does not open in the middle of the chord.
  m_menu_cancelled |= m_vr_flat_chord && chord_forming;
  switch (m_menu)
  {
  case MenuState::Idle:
    if (menu)
    {
      m_menu = MenuState::Waiting;
      m_menu_since = now_ns;
      m_menu_cancelled = false;
    }
    break;
  case MenuState::Waiting:
    if (!menu)
    {
      m_menu = MenuState::Idle;
      m_menu_pulse_until = now_ns + PULSE_NS;
    }
    else if (now_ns - m_menu_since >= MENU_TAP_NS)
    {
      m_menu = MenuState::Passing;
    }
    break;
  case MenuState::Passing:
    if (!menu)
    {
      m_menu = MenuState::Idle;
    }
    else if (!m_menu_cancelled && now_ns - m_menu_since >= MENU_HOLD_NS)
    {
      m_menu = MenuState::Done;
      events.open_menu = true;
    }
    break;
  case MenuState::Done:
    if (!menu)
      m_menu = MenuState::Idle;
    break;
  }
  left.menu_button = false;
  right.menu_button = m_menu == MenuState::Passing || now_ns < m_menu_pulse_until;

  // ---- View ----
  const bool view = left.view_button || right.view_button;
  const bool right_bumper_raw = raw[RIGHT].bumper_button;
  const bool left_bumper_raw = raw[LEFT].bumper_button;
  const bool right_trigger_raw = IsDown(raw[RIGHT], TRIGGER);
  if (view && !m_view_down)
  {
    m_view_since = now_ns;
    m_view_used = false;
    m_view_cancelled = false;
    m_left_bumper_done = false;
    m_right_bumper_down = false;
    m_left_bumper_down = false;
    m_right_trigger_down = false;
    // What was down before View is the game's.
    m_right_bumper_ignored = true;
    m_left_bumper_ignored = true;
    m_right_trigger_ignored = true;
  }
  m_right_bumper_ignored = m_right_bumper_ignored && right_bumper_raw;
  m_left_bumper_ignored = m_left_bumper_ignored && left_bumper_raw;
  m_right_trigger_ignored = m_right_trigger_ignored && right_trigger_raw;
  if (view)
  {
    const bool right_bumper = right_bumper_raw && !m_right_bumper_ignored;
    const bool left_bumper = left_bumper_raw && !m_left_bumper_ignored;
    const bool right_trigger = right_trigger_raw && !m_right_trigger_ignored;

    // The VR / Flat chord being made, in any order and as slowly as it takes: this View neither
    // stops the game nor saves or loads, also not as the buttons are let go.
    if (chord_forming)
      m_view_used = m_view_cancelled = true;

    if (m_right_bumper_down && !right_bumper && !m_view_cancelled)
      events.quick_save = true;
    m_view_used |= right_bumper;
    m_right_bumper_down = right_bumper;

    if (left_bumper && !m_left_bumper_down)
    {
      m_left_bumper_since = now_ns;
      m_left_bumper_done = false;
    }
    m_left_bumper_down = left_bumper;
    if (left_bumper)
    {
      m_view_used = true;
      if (!m_view_cancelled && !m_left_bumper_done &&
          now_ns - m_left_bumper_since >= QUICK_LOAD_NS)
      {
        m_left_bumper_done = true;
        events.quick_load = true;
      }
    }

    const float trigger = raw[RIGHT].trigger_value;
    const bool pulled =
        right_trigger && (trigger > (m_right_trigger_down ? TRIGGER_OFF : TRIGGER_ON) ||
                          (raw[RIGHT].trigger_button && trigger <= 0.0f));
    if (m_right_trigger_down && !pulled)
      events.fast_forward = true;
    m_view_used |= pulled;
    m_right_trigger_down = pulled;

    if (!m_view_used)
    {
      const s64 held = now_ns - m_view_since;
      events.stopping = held >= STOP_NS / 2;
      if (held >= STOP_NS)
      {
        events.stop = true;
        events.stopping = false;
        m_view_used = true;
      }
    }

    // Their own presses are for these, not the game.
    m_swallowed[RIGHT][BUMPER] |= right_bumper;
    m_swallowed[LEFT][BUMPER] |= left_bumper;
    m_swallowed[RIGHT][TRIGGER] |= right_trigger;
  }
  else
  {
    if (m_view_down && !m_view_used && now_ns - m_view_since < VIEW_TAP_NS)
      m_view_pulse_until = now_ns + PULSE_NS;
    m_right_trigger_down = false;
  }
  m_view_down = view;
  right.view_button = false;
  left.view_button = now_ns < m_view_pulse_until;

  // ---- L3 and R3: the game sees a click as it is, until it becomes the hold ----
  for (const std::size_t hand : {LEFT, RIGHT})
  {
    // L3 Switches Immersive Mode off: L3 is only the game's.
    if (hand == LEFT && !m_l3_switches_display)
    {
      m_stick_holds[hand] = {};
      continue;
    }
    const State& state = (*controllers)[hand];
    StickHold& hold = m_stick_holds[hand];
    if (state.thumbstick_button && !hold.down)
    {
      hold.since = now_ns;
      hold.done = false;
      // Pushed in while moving, or turning a camera: not this.
      hold.ignored = Deflection(state) > 0.5f;
    }
    hold.down = state.thumbstick_button;
    if (hold.down && !hold.ignored && !hold.done && now_ns - hold.since >= STICK_HOLD_NS)
    {
      hold.done = true;
      (hand == LEFT ? events.switch_mode : events.reset_screen) = true;
      m_swallowed[hand][STICK] = true;
    }
  }

  // ---- A hand holding the screen ----
  if (grab_hand >= 0)
  {
    const auto hand = static_cast<std::size_t>(grab_hand);
    m_swallowed[hand][GRIP] = true;
    m_stick_swallowed[hand] = true;
    for (const std::size_t button : {DPAD_UP, DPAD_DOWN, DPAD_LEFT, DPAD_RIGHT})
      m_swallowed[LEFT][button] |= IsDown(left, button);
    for (State& state : *controllers)
      state.screen_hit = {};
    ClearStick(&(*controllers)[hand]);
  }

  if (touch_hand >= 0)
    m_swallowed[static_cast<std::size_t>(touch_hand)][TRIGGER] = true;

  for (const int holding : {stats_hand, scale_hand})
  {
    if (holding < 0)
      continue;
    const auto hand = static_cast<std::size_t>(holding);
    m_swallowed[hand][GRIP] = true;
    m_stick_swallowed[hand] = true;
    (*controllers)[hand].screen_hit = {};
    ClearStick(&(*controllers)[hand]);
  }

  Swallow(controllers, raw);
  return events;
}
}  // namespace VR::UI

#endif  // ENABLE_VR
