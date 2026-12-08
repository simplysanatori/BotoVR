// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Common/CommonTypes.h"

// The VR / Flat chord (both bumpers, View and Menu; Azahar for Frame's rules): it fires once per
// press. After a switch, and when a mode begins, the four read as up until all four have been seen
// up, no earlier than a second after the first frame that follows. The buttons are still held as
// the new mode starts, and its input may first report them up for a moment (Steam Input's gamepad
// starts at zero, then reports the held buttons as fresh presses): a latch that waited for the
// release alone fired the chord again. One thread; times in that thread's clock.
namespace Common::VR
{
class ChordLatch
{
public:
  static constexpr s64 COOLDOWN_NS = 1'000'000'000;

  // A switch was asked for, or a mode began.
  void Arm()
  {
    m_latched = true;
    m_started = false;
  }

  // One frame. `any`: one of the four is down. True while latched: the four are to read as up.
  bool Latched(bool any, s64 now_ns)
  {
    if (!m_latched)
      return false;
    if (!m_started)
    {
      m_started = true;
      m_since_ns = now_ns;
    }
    if (!any && now_ns - m_since_ns >= COOLDOWN_NS)
      m_latched = false;
    return m_latched;
  }

  // One frame. `all`: the four are down. True once, as the chord is made; then it latches.
  bool Update(bool all, bool any, s64 now_ns)
  {
    if (Latched(any, now_ns) || !all)
      return false;
    Arm();
    return true;
  }

private:
  bool m_latched = true;
  bool m_started = false;
  s64 m_since_ns = 0;
};
}  // namespace Common::VR
