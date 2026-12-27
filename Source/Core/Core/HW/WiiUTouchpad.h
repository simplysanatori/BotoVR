// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version

// Touchpad, from Azahar VR: a gamepad's touchpad lies over the whole of the GamePad's screen. A
// finger on it is the touch (Tap for Input), or a press of the pad is and a finger only points
// (Click for Input). No SDL here (unit tested).

#pragma once

#include <array>
#include <optional>

#include "InputCommon/ControllerInterface/CoreDevice.h"

namespace WiiUPads
{
using TouchPoint = std::array<float, 2>;  // 0 to 1 from the upper left

enum class TouchpadMode
{
  Tap,
  Click,
};

enum class TouchpadSide
{
  Left,
  Right,
  Both,
};

enum class PointerDot
{
  Off,
  WhileTouching,
  Always,
};

// Who touches: the last source that began to. When it lets go the touch ends; one that stayed down
// under it has to let go and touch again.
template <size_t N>
class TouchOwner
{
public:
  void Set(size_t source, const std::optional<TouchPoint>& point)
  {
    if (point && !m_points[source])
      m_owner = source;
    else if (!point && m_owner == source)
      m_owner = N;
    m_points[source] = point;
  }
  std::optional<TouchPoint> Get() const { return m_owner < N ? m_points[m_owner] : std::nullopt; }
  bool Owns(size_t source) const { return m_owner == source; }

private:
  std::array<std::optional<TouchPoint>, N> m_points;
  size_t m_owner = N;
};

// One touchpad.
class Touchpad
{
public:
  using Sample = ciface::Core::Device::Touchpad;
  // No sample: there is none, or the GamePad's screen is hidden.
  void Update(const std::optional<Sample>& sample, TouchpadMode mode);

  std::optional<TouchPoint> GetTouch() const
  {
    return m_touching ? std::optional(m_point) : std::nullopt;
  }
  // A finger is on it, or it is pressed.
  bool IsPointing() const { return m_pointing; }
  bool IsThere() const { return m_there; }
  const TouchPoint& GetPoint() const { return m_point; }

private:
  TouchPoint m_point{0.5f, 0.5f};
  bool m_there = false;
  bool m_pointing = false;
  bool m_touching = false;
  bool m_down = true;  // it has to let go first
};

// The touchpads of one gamepad, and the dot.
class Touchpads
{
public:
  enum Index
  {
    LEFT,
    RIGHT,  // or the only one
    MOUSE,  // in VR, for the dot only
  };
  struct Mouse
  {
    TouchPoint point{};
    bool moved = false;  // not long ago
  };
  struct Settings
  {
    TouchpadMode mode = TouchpadMode::Tap;
    TouchpadMode left_mode = TouchpadMode::Tap;  // with Both
    TouchpadSide side = TouchpadSide::Right;
    PointerDot dot = PointerDot::WhileTouching;
  };
  void Update(const std::vector<Touchpad::Sample>& samples, bool screen_shown,
              const Settings& settings);
  const Touchpad& Get(Index index) const { return m_pads[index]; }
  // The dot, when no beam touches. owner: which of these does.
  std::optional<TouchPoint> GetDot(std::optional<Index> owner, const std::optional<Mouse>& mouse,
                                   PointerDot dot);

private:
  std::array<Touchpad, 2> m_pads;
  Index m_recent = RIGHT;  // the last one a finger came to
  std::optional<Index> m_last_dot;
};
}  // namespace WiiUPads
