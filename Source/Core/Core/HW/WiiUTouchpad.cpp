// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version

#include "Core/HW/WiiUTouchpad.h"

#include <algorithm>
#include <utility>

namespace WiiUPads
{
void Touchpad::Update(const std::optional<Sample>& sample, TouchpadMode mode)
{
  m_there = sample.has_value();
  const bool click = sample && sample->click;
  const bool contact = sample && sample->contact;
  // A click that is held stays where it was should the pad lose the finger, which may then be at 0.
  const bool held = mode == TouchpadMode::Click && click && m_touching;
  m_pointing = contact || click;
  if (contact || (click && !held))
    m_point = {std::clamp(sample->x, 0.0f, 1.0f), std::clamp(sample->y, 0.0f, 1.0f)};

  const bool down = mode == TouchpadMode::Click ? click : contact;
  const bool was_down = std::exchange(m_down, down);
  m_touching = down && (m_touching || !was_down);
}

void Touchpads::Update(const std::vector<Touchpad::Sample>& samples, bool screen_shown,
                       const Settings& settings)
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
    m_pads[index].Update(pads[index], modes[index]);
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
