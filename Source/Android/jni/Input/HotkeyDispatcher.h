// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <functional>
#include <vector>

namespace Core
{
class System;
}

// Boto VR's Android hotkeys: the emulation controls Dolphin's HotkeyScheduler does not have, the
// VR adjustments and Return to Main Menu. HotkeyScheduler polls the inputs and calls Dispatch on
// its thread.
namespace HotkeyDispatcher
{
// Wakes MainAndroid's Run() loop after a hotkey stopped the game. Set before
// HotkeyScheduler::Start.
void SetStopRequestCallback(std::function<void()> on_stop_requested);

const std::vector<int>& GetSupportedHotkeys();

// Call every poll_period_ms with the hotkeys' states up to date.
void Dispatch(Core::System& system, int poll_period_ms);
}  // namespace HotkeyDispatcher
