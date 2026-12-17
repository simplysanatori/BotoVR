// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// SPDX-License-Identifier: GPL-3.0-or-later

#include "VideoCommon/VR/FrameUI/home_mirror.h"

#include <algorithm>
#include <cmath>

namespace VR::UI
{
namespace
{
using namespace FrameXr::Input;
using Type = Common::VR::HomePanelEvent::Type;
using Button = Common::VR::HomePanelEvent::Button;

constexpr s64 RECENTRE_NS = 1'000'000'000;
// A stick click while the stick is pushed over further than this is ignored (as in a game).
constexpr float CLICK_MAX_DEFLECTION = 0.5f;
// A press keeps its point for PRESS_HOLD_NS whatever the ray does (pulling a trigger jerks it),
// then while the ray stays within SLOP metres of it: past that a held button drags. After the
// release, a second press within DOUBLE_CLICK_NS and DOUBLE_CLICK_SLOP of the panel's width lands
// on the same point, so Qt sees a double click.
constexpr float SLOP = 0.012f;
constexpr s64 PRESS_HOLD_NS = 150'000'000;
constexpr float DOUBLE_CLICK_SLOP = 0.025f;
constexpr s64 DOUBLE_CLICK_NS = 450'000'000;
// Stick Y scrolls: nothing below WHEEL_DEAD, up to WHEEL_RATE notches a second at full tilt.
constexpr float WHEEL_DEAD = 0.2f;
constexpr float WHEEL_RATE = 12.0f;
constexpr float TRIGGER_ON = 0.55f;
constexpr float TRIGGER_OFF = 0.40f;

Common::VR::HomePanelEvent Make(Type type, Button button = Button::Left, float u = 0.0f,
                                float v = 0.0f)
{
  Common::VR::HomePanelEvent event;
  event.type = type;
  event.button = button;
  event.u = u;
  event.v = v;
  return event;
}
}  // namespace

void HomeMirror::Hide()
{
  if (!m_shown)
    return;
  m_shown = false;
  if (m_left_down)
  {
    Send(Make(Type::Release, Button::Left, m_last_u, m_last_v));
    m_left_down = false;
  }
  if (m_pointer_in)
  {
    Send(Make(Type::Leave));
    m_pointer_in = false;
  }
  m_sticky = false;
  m_wheel = 0.0f;
  m_last_time = 0;
}

HomeMirror::Result HomeMirror::Update(const PanelQuad& quad, const Input& in)
{
  Result result;
  const s64 now = in.time_ns;
  if (!m_shown)
  {
    m_shown = true;
    // Nothing from a button already held when the panel appears.
    m_prev_a = m_prev_b = m_prev_stick_click = true;
    m_stick_click_valid = false;
    for (std::size_t h = 0; h < 2; ++h)
      m_trigger_down[h] = in.hands[h].trigger > TRIGGER_OFF;
  }
  const float dt =
      m_last_time ? std::min(0.1f, static_cast<float>(now - m_last_time) * 1e-9f) : 0.0f;
  m_last_time = now;

  std::array<QuadHit, 2> hit{};
  std::array<bool, 2> trigger_edge{};
  for (std::size_t h = 0; h < 2; ++h)
  {
    const Hand& hand = in.hands[h];
    if (hand.active && !in.moving)
      hit[h] = IntersectQuad(RayFromPose(hand.aim), quad);
    const bool down = m_trigger_down[h] ? hand.trigger > TRIGGER_OFF : hand.trigger > TRIGGER_ON;
    trigger_edge[h] = down && !m_trigger_down[h];
    m_trigger_down[h] = down;
    // The hand that pulls its trigger on the panel points from now on.
    if (trigger_edge[h] && hit[h].in_bounds && !m_left_down)
      m_active_hand = static_cast<int>(h);
  }

  // The pointing hand: the active one, else the other one if only it is on the panel. A held
  // button keeps its hand (and the pointer clamps to the edge off the panel).
  int p = -1;
  if (m_left_down)
    p = m_active_hand;
  else if (hit[m_active_hand].in_bounds)
    p = m_active_hand;
  else if (hit[1 - m_active_hand].in_bounds)
    p = 1 - m_active_hand;
  const bool held = m_left_down;
  const bool on = p >= 0 && (hit[p].in_bounds || (held && hit[p].on_plane));
  float u = m_last_u;
  float v = m_last_v;
  if (on)
  {
    u = std::clamp(hit[p].u, 0.0f, 1.0f);
    v = std::clamp(hit[p].v, 0.0f, 1.0f);
    if (hit[p].in_bounds)
    {
      result.cursor = hit[p].point_world;
      result.hand = p;
    }
    if (m_sticky)
    {
      const float distance =
          std::hypot((u - m_sticky_u) * quad.width_m, (v - m_sticky_v) * quad.height_m);
      const bool hold = held && now < m_press_hold_until;
      const float slop = held ? SLOP : DOUBLE_CLICK_SLOP * quad.width_m;
      if (hold || (distance < slop && (held || now < m_sticky_until)))
      {
        u = m_sticky_u;
        v = m_sticky_v;
      }
      else
      {
        m_sticky = false;
      }
    }
    if (!m_pointer_in || u != m_last_u || v != m_last_v)
    {
      Send(Make(Type::Move, Button::Left, u, v));
      m_pointer_in = true;
      m_last_u = u;
      m_last_v = v;
    }
  }
  else if (m_pointer_in && !held)
  {
    Send(Make(Type::Leave));
    m_pointer_in = false;
    m_sticky = false;
  }
  const bool on_panel = on && hit[p].in_bounds;
  const auto keep_point = [&] {
    if (!m_sticky)
    {
      m_sticky = true;
      m_sticky_u = u;
      m_sticky_v = v;
    }
  };

  // Left button: the pointing hand's trigger, or A. A press needs the pointer on the panel.
  const bool a_edge = in.a && !m_prev_a;
  m_prev_a = in.a;
  const bool left_press = (p >= 0 && trigger_edge[p]) || a_edge;
  const bool left_hold = (p >= 0 && m_trigger_down[p]) || in.a;
  if (m_left_down && !left_hold)
  {
    Send(Make(Type::Release, Button::Left, u, v));
    m_left_down = false;
    m_sticky_until = now + DOUBLE_CLICK_NS;
  }
  if (on_panel && left_press && !m_left_down)
  {
    keep_point();
    m_press_hold_until = now + PRESS_HOLD_NS;
    Send(Make(Type::Press, Button::Left, u, v));
    m_left_down = true;
  }

  // Right Stick Click: a short click is a right click (sent when let go), held: the panel back.
  const bool click = in.right_stick_click;
  if (click && !m_prev_stick_click)
  {
    m_stick_click_valid = std::abs(in.right_stick_x) <= CLICK_MAX_DEFLECTION &&
                          std::abs(in.hands[1].stick_y) <= CLICK_MAX_DEFLECTION;
    m_stick_click_since = now;
  }
  if (click && m_stick_click_valid && now - m_stick_click_since >= RECENTRE_NS)
  {
    m_stick_click_valid = false;
    result.recentre = true;
  }
  if (!click && m_prev_stick_click && m_stick_click_valid)
  {
    m_stick_click_valid = false;
    if (on_panel && !m_left_down)
    {
      keep_point();
      Send(Make(Type::Press, Button::Right, u, v));
      Send(Make(Type::Release, Button::Right, u, v));
      m_sticky_until = now + DOUBLE_CLICK_NS;
    }
  }
  m_prev_stick_click = click;

  // B: back (Escape closes a menu or a dialog).
  if (in.b && !m_prev_b)
    Send(Make(Type::Escape));
  m_prev_b = in.b;

  // Stick Y (whichever stick is pushed further): the wheel, while on the panel.
  float y = in.hands[0].stick_y;
  if (std::abs(in.hands[1].stick_y) > std::abs(y))
    y = in.hands[1].stick_y;
  if (on && !held && std::abs(y) > WHEEL_DEAD)
  {
    const float k = (std::abs(y) - WHEEL_DEAD) / (1.0f - WHEEL_DEAD);
    m_wheel += std::copysign(WHEEL_RATE * k * k, y) * dt;
    if (std::abs(m_wheel) >= 0.25f)
    {
      Common::VR::HomePanelEvent event = Make(Type::Wheel, Button::Left, u, v);
      event.wheel = m_wheel;
      Send(event);
      m_wheel = 0.0f;
    }
  }
  else
  {
    m_wheel = 0.0f;
  }
  return result;
}
}  // namespace VR::UI
