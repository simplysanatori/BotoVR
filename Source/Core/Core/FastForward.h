// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

namespace Core
{
class System;
}

// Fast Forward: the VR controls (View + Right Trigger), the VR menu and the flat window's
// shortcut. It sets the emulation speed on the run's config layer, and what the game's sound does
// at that speed (Fast Forward Audio). Host thread.
namespace FastForward
{
enum class Audio : int
{
  SpedUp,       // as Dolphin plays a faster game: higher in pitch
  NormalPitch,  // Dolphin's Preserve Pitch while it is on
  Muted,
};

void Set(Core::System& system, bool on);
bool IsOn();
// Fast Forward is on and its sound is muted (the flat window's throttle mute leaves it so).
bool MutesAudio();
}  // namespace FastForward
