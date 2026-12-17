// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// When the VR home runs (VideoCommon/VR/VRHome.h): with VR chosen and no game, Boto VR's own window
// is in the headset in a session of Boto VR's (on the home's panel), as Azahar VR's is; with Flat
// chosen it is on SteamVR's theater screen (TheaterDock). A game ends the home before it boots, and
// a VR game that ends brings it back.
//
// In Game Mode on Linux, or with BOTOVR_VR_HOME=1 (a mock headset); BOTOVR_VR_HOME=0 turns it off.

#pragma once

#include <chrono>
#include <functional>

#include <QObject>

class QTimer;
class TheaterDock;
class VRModeSwitch;

namespace Core
{
class System;
}

class VRHomeDriver final : public QObject
{
public:
  // `idle`: no game runs and none is on its way. `active` is told when the home starts and ends
  // (GUI thread). nullptr: no VR home here.
  static VRHomeDriver* Install(QObject* parent, Core::System& system, VRModeSwitch* mode,
                               TheaterDock* dock, std::function<bool()> idle,
                               std::function<void(bool)> active);
  ~VRHomeDriver() override;

  // VR is chosen: with no game the window is to be in the home, not on the theater screen.
  bool Wanted() const;
  bool IsRunning() const { return m_started; }
  // A game is to boot: the home ends now (its session is gone when this returns).
  void BeforeGame();

private:
  using Clock = std::chrono::steady_clock;

  VRHomeDriver(QObject* parent, Core::System& system, VRModeSwitch* mode, TheaterDock* dock,
               std::function<bool()> idle, std::function<void(bool)> active);
  void Update();
  void Start();
  void Stop();

  Core::System& m_system;
  VRModeSwitch* const m_mode;
  TheaterDock* const m_dock;
  const std::function<bool()> m_idle;
  const std::function<void(bool)> m_active;
  QTimer* m_timer = nullptr;
  bool m_started = false;
  bool m_leaving = false;
  Clock::time_point m_retry_at{};
};
