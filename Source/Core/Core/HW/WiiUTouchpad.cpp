// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version

#include "Core/HW/WiiUTouchpad.h"

#include <algorithm>
#include <utility>

namespace WiiUPads
{
void MouseCursor::Update(const Input& input, s64 now_ns)
{
  const bool down = input.on && input.down;
  const bool was_down = std::exchange(m_down, down);
  const bool was_held = m_held;
  m_held = down && (m_held || !was_down);
  if (!m_held)
    m_gap = false;

  bool past_edge = false;
  if (input.on)
  {
    for (size_t i = 0; i < m_point.size(); ++i)
    {
      const float to = m_point[i] + input.motion[i];
      past_edge |= to < 0.0f || to > 1.0f;
      m_point[i] = std::clamp(to, 0.0f, 1.0f);
    }
  }
  if (m_gap)
  {
    m_gap = now_ns < m_gap_until_ns;
  }
  else if (input.recentre && past_edge && was_held && m_held)
  {
    m_point = {0.5f, 0.5f};
    m_gap = true;
    m_gap_until_ns = now_ns + RECENTRE_GAP_NS;
  }
}

void Touchpad::Update(const std::optional<Sample>& sample, TouchpadMode mode, bool recentre,
                      s64 now_ns)
{
  m_there = sample.has_value();
  const bool click = sample && sample->click;
  const bool contact = sample && sample->contact;
  // A click that is held stays where it was should the pad lose the finger, which may then be at 0.
  const bool stays = mode == TouchpadMode::Click && click && m_held;
  m_pointing = contact || click;

  const bool down = mode == TouchpadMode::Click ? click : contact;
  const bool was_down = std::exchange(m_down, down);
  const bool was_held = m_held;
  m_held = down && (m_held || !was_down);
  if (!m_held)
  {
    m_offset = {};
    m_gap = m_at_edge = false;
  }

  bool at_edge = m_at_edge;
  if (contact || (click && !stays))
  {
    const TouchPoint to{sample->x + m_offset[0], sample->y + m_offset[1]};
    at_edge = std::ranges::any_of(
        to, [](float v) { return v <= TOUCHPAD_EDGE || v >= 1.0f - TOUCHPAD_EDGE; });
    m_point = {std::clamp(to[0], 0.0f, 1.0f), std::clamp(to[1], 0.0f, 1.0f)};
  }
  if (m_gap)
  {
    m_gap = now_ns < m_gap_until_ns;
  }
  else if (recentre && was_held && m_held && at_edge && !m_at_edge)
  {
    // The finger goes on from there.
    m_offset = {0.5f - sample->x, 0.5f - sample->y};
    m_point = {0.5f, 0.5f};
    m_gap = true;
    m_gap_until_ns = now_ns + RECENTRE_GAP_NS;
    at_edge = false;
  }
  m_at_edge = m_held && at_edge;
}

void Touchpads::Update(const std::vector<Touchpad::Sample>& samples, bool screen_shown,
                       const Settings& settings, s64 now_ns)
{
  std::array<std::optional<Touchpad::Sample>, 2> pads;
  std::array<TouchpadMode, 2> modes{settings.mode, settings.mode};
  if (screen_shown && samples.size() == 1)
  {
    pads[RIGHT] = samples[0];
  }
  else if (screen_shown && samples.size() > 1)
  {
    if (settings.side != TouchpadSide::Right)
      pads[LEFT] = samples[0];
    if (settings.side != TouchpadSide::Left)
      pads[RIGHT] = samples[1];
    if (settings.side == TouchpadSide::Both)
      modes[LEFT] = settings.left_mode;
  }
  for (const Index index : {RIGHT, LEFT})
  {
    const bool pointed = m_pads[index].IsPointing();
    m_pads[index].Update(pads[index], modes[index], settings.recentre, now_ns);
    if (m_pads[index].IsPointing() && !pointed)
      m_recent = index;
  }
}

std::optional<TouchPoint> Touchpads::GetDot(std::optional<Index> owner,
                                            const std::optional<Mouse>& mouse, PointerDot dot)
{
  std::optional<Index> at = owner;
  if (!at && m_pads[m_recent].IsPointing())
    at = m_recent;
  for (const Index index : {RIGHT, LEFT})
  {
    if (!at && m_pads[index].IsPointing())
      at = index;
  }
  if (!at && mouse && mouse->moved)
    at = MOUSE;

  if (at)
  {
    m_last_dot = at;
  }
  else if (dot == PointerDot::Always)
  {
    if (m_last_dot && *m_last_dot != MOUSE && m_pads[*m_last_dot].IsThere())
      at = m_last_dot;
    else if (mouse)
      at = MOUSE;
  }
  if (!at || dot == PointerDot::Off || (at == MOUSE && !mouse))
    return std::nullopt;
  return at == MOUSE ? mouse->point : m_pads[*at].GetPoint();
}
}  // namespace WiiUPads
