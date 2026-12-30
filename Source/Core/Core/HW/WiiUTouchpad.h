// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version

// Touchpad, from Azahar VR: a gamepad's touchpad lies over the whole of the GamePad's screen. A
// finger on it is the touch (Tap for Input), or a press of the pad is and a finger only points
// (Click for Input). No SDL here (unit tested).

#pragma once

#include <array>
#include <optional>
#include <vector>

#include "Common/CommonTypes.h"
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

// Recentre at Edge: a drag that runs into an edge lifts for this long, and touches again at the middle.
constexpr s64 RECENTRE_GAP_NS = 50'000'000;
// A finger this near a touchpad's edge is at it.
constexpr float TOUCHPAD_EDGE = 0.02f;

// The mouse in the headset, Mouse Mode: Secondary Screen. Its counts move a cursor that stays on the
// GamePad's screen, and Left Click touches there.
class MouseCursor
{
public:
  struct Input
  {
    bool on = false;      // there is a mouse, and the screen is shown
    TouchPoint motion{};  // since the last time, in screens
    bool down = false;
    bool recentre = false;
  };
  void Update(const Input& input, s64 now_ns);

  std::optional<TouchPoint> GetTouch() const
  {
    return m_held && !m_gap ? std::optional(m_point) : std::nullopt;
  }
  const TouchPoint& GetPoint() const { return m_point; }

private:
  TouchPoint m_point{0.5f, 0.5f};
  bool m_down = true;  // it has to let go first
  bool m_held = false;
  bool m_gap = false;
  s64 m_gap_until_ns = 0;
};

// One touchpad.
class Touchpad
{
public:
  using Sample = ciface::Core::Device::Touchpad;
  // No sample: there is none, or the GamePad's screen is hidden.
  void Update(const std::optional<Sample>& sample, TouchpadMode mode, bool recentre = false,
              s64 now_ns = 0);

  std::optional<TouchPoint> GetTouch() const
  {
    return m_held && !m_gap ? std::optional(m_point) : std::nullopt;
  }
  // A finger is on it, or it is pressed.
  bool IsPointing() const { return m_pointing; }
  bool IsThere() const { return m_there; }
  const TouchPoint& GetPoint() const { return m_point; }

private:
  TouchPoint m_point{0.5f, 0.5f};
  bool m_there = false;
  bool m_pointing = false;
  bool m_held = false;  // it touches, but for a gap
  bool m_down = true;   // it has to let go first
  bool m_at_edge = false;
  bool m_gap = false;
  s64 m_gap_until_ns = 0;
  // From the finger to the point, after the first time at an edge.
  TouchPoint m_offset{};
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
    bool recentre = false;
  };
  void Update(const std::vector<Touchpad::Sample>& samples, bool screen_shown,
              const Settings& settings, s64 now_ns = 0);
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
