// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "DolphinQt/VRHomeDriver.h"

#include <cstdlib>
#include <string_view>
#include <utility>

#include <QTimer>

#include "Common/Logging/Log.h"
#include "Core/Core.h"
#include "Core/ModeSwitch.h"
#include "Core/System.h"
#include "DolphinQt/Host.h"
#include "DolphinQt/QtUtils/QueueOnObject.h"
#include "DolphinQt/TheaterDock.h"
#include "DolphinQt/VRModeSwitch.h"

#if defined(ENABLE_VR) && defined(__linux__)
#include "VideoCommon/VR/VRHome.h"
#define BOTOVR_HAS_VR_HOME 1
#endif

namespace
{
// How often the mode is looked at: a choice in the window or the VR menu, a game's end.
constexpr int POLL_MS = 250;
// A home that could not start (no runtime, SteamVR gone) is not tried again for this long.
constexpr auto RETRY_AFTER = std::chrono::seconds(15);
}  // namespace

VRHomeDriver* VRHomeDriver::Install(QObject* parent, Core::System& system, VRModeSwitch* mode,
                                    TheaterDock* dock, std::function<bool()> idle,
                                    std::function<void(bool)> active)
{
#ifdef BOTOVR_HAS_VR_HOME
  const char* const env = std::getenv("BOTOVR_VR_HOME");
  const std::string_view wanted = env ? env : "";
  if (wanted == "0" || (wanted != "1" && !Host::IsGameMode()))
    return nullptr;
  return new VRHomeDriver(parent, system, mode, dock, std::move(idle), std::move(active));
#else
  return nullptr;
#endif
}

VRHomeDriver::VRHomeDriver(QObject* parent, Core::System& system, VRModeSwitch* mode,
                           TheaterDock* dock, std::function<bool()> idle,
                           std::function<void(bool)> active)
    : QObject(parent), m_system(system), m_mode(mode), m_dock(dock), m_idle(std::move(idle)),
      m_active(std::move(active))
{
  m_timer = new QTimer(this);
  connect(m_timer, &QTimer::timeout, this, &VRHomeDriver::Update);
  m_timer->start(POLL_MS);
  NOTICE_LOG_FMT(CORE, "VR home: on");
  QTimer::singleShot(0, this, &VRHomeDriver::Update);
}

VRHomeDriver::~VRHomeDriver()
{
  if (m_started)
    Stop();
}

bool VRHomeDriver::Wanted() const
{
  return m_mode->GetMode() == ModeSwitch::Mode::VR;
}

void VRHomeDriver::BeforeGame()
{
  if (m_leaving && m_dock)
    m_dock->CancelLeave();
  m_leaving = false;
  if (m_started)
    Stop();
}

void VRHomeDriver::Update()
{
#ifdef BOTOVR_HAS_VR_HOME
  const bool idle = m_idle() && !m_mode->IsSwitching();
  if (m_started && !VR::Home::IsRunning())
  {
    // It ended by itself: the runtime stopped it, or it never got going.
    const std::string failure = VR::Home::GetFailure();
    Stop();
    if (!failure.empty())
      m_retry_at = Clock::now() + RETRY_AFTER;
    if (m_dock && idle)
      m_dock->Show();
    return;
  }

  const bool want = idle && Wanted() && Clock::now() >= m_retry_at;
  if (want && !m_started && !m_leaving)
  {
    // Out of SteamVR's theater first, as before a VR game.
    if (m_dock && m_dock->Leave([this] {
          m_leaving = false;
          if (m_idle() && Wanted())
            Start();
        }))
    {
      m_leaving = true;
      return;
    }
    Start();
  }
  else if (!want && m_started && idle)
  {
    Stop();
    if (m_dock)
      m_dock->Show();
  }
#endif
}

void VRHomeDriver::Start()
{
#ifdef BOTOVR_HAS_VR_HOME
  if (m_started)
    return;
  // The menu's jobs run on this thread, as in a game.
  const bool started = VR::Home::Start([this] {
    QueueOnObject(this, [this] { Core::HostDispatchJobs(m_system); });
  });
  if (!started)
    return;
  NOTICE_LOG_FMT(CORE, "VR home: started");
  m_started = true;
  if (m_active)
    m_active(true);
#endif
}

void VRHomeDriver::Stop()
{
#ifdef BOTOVR_HAS_VR_HOME
  if (m_active)
    m_active(false);
  VR::Home::Stop();
  m_started = false;
  NOTICE_LOG_FMT(CORE, "VR home: stopped");
#endif
}
