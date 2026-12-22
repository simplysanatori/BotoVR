// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "jni/Input/HotkeyDispatcher.h"

#include <algorithm>
#include <utility>

#include "Common/Config/Config.h"

#include "Core/Config/GraphicsSettings.h"
#include "Core/Core.h"
#include "Core/HW/ProcessorInterface.h"
#include "Core/HotkeyManager.h"
#include "Core/System.h"

#ifdef ENABLE_VR
#include "VideoCommon/VR/OpenXRManager.h"
#endif

namespace HotkeyDispatcher
{
namespace
{
// How long HK_ANDROID_RETURN_TO_MAIN_MENU must be held.
constexpr int RETURN_MENU_HOLD_MS = 3000;

std::function<void()> s_on_stop_requested;
int s_return_menu_hold_ms = 0;

bool IsHotkey(int id, bool held = false)
{
  return HotkeyManagerEmu::IsPressed(id, held);
}

void StopEmulation(Core::System& system)
{
  Core::Stop(system);
  // Wake the Run() wait loop so it observes !Core::IsRunning and exits.
  if (s_on_stop_requested)
    s_on_stop_requested();
}
}  // namespace

void SetStopRequestCallback(std::function<void()> on_stop_requested)
{
  s_on_stop_requested = std::move(on_stop_requested);
}

const std::vector<int>& GetSupportedHotkeys()
{
  static const std::vector<int> supported{
      HK_PLAY_PAUSE,
      HK_STOP,
      HK_RESET,
      HK_FRAME_ADVANCE,
      HK_VR_TOGGLE_OPENXR,
      HK_VR_RESET_POSITION,
      HK_VR_DECREASE_UNITS_PER_METER,
      HK_VR_INCREASE_UNITS_PER_METER,
      HK_VR_DECREASE_LEAN_BACK_ANGLE,
      HK_VR_INCREASE_LEAN_BACK_ANGLE,
      HK_VR_TOGGLE_ENABLE_CAMERA_FORWARD,
      HK_VR_DECREASE_CAMERA_FORWARD,
      HK_VR_INCREASE_CAMERA_FORWARD,
      HK_VR_TOGGLE_ENABLE_CAMERA_HEIGHT,
      HK_VR_DECREASE_CAMERA_HEIGHT,
      HK_VR_INCREASE_CAMERA_HEIGHT,
      HK_VR_TOGGLE_VIRTUAL_SCREEN,
      HK_VR_DECREASE_SCREEN_DISTANCE,
      HK_VR_INCREASE_SCREEN_DISTANCE,
      HK_VR_DECREASE_SCREEN_SIZE,
      HK_VR_INCREASE_SCREEN_SIZE,
      HK_VR_DECREASE_SCREEN_CURVATURE,
      HK_VR_INCREASE_SCREEN_CURVATURE,
      HK_VR_TOGGLE_DONT_CLEAR_SCREEN,
      HK_VR_TOGGLE_FORCE_VBI,
      HK_VR_TOGGLE_REMOVE_CINEMATIC_BARS,
      HK_ANDROID_RETURN_TO_MAIN_MENU,
  };
  return supported;
}

void Dispatch(Core::System& system, int poll_period_ms)
{
  if (IsHotkey(HK_PLAY_PAUSE))
  {
    const Core::State current = Core::GetState(system);
    if (current == Core::State::Running)
      Core::SetState(system, Core::State::Paused);
    else if (current == Core::State::Paused)
      Core::SetState(system, Core::State::Running);
  }

  if (IsHotkey(HK_STOP))
  {
    StopEmulation(system);
    return;
  }

  if (IsHotkey(HK_RESET))
    system.GetProcessorInterface().ResetButton_Tap();

  if (IsHotkey(HK_FRAME_ADVANCE))
    Core::DoFrameStep(system);

  // The speed limit is off while the bound input is held.
  Core::SetIsThrottlerTempDisabled(IsHotkey(HK_TOGGLE_THROTTLE, true));

  // ---------- VR ----------

  if (IsHotkey(HK_VR_TOGGLE_OPENXR))
  {
    Config::SetCurrent(Config::GFX_VR_ENABLE_OPENXR,
                       !Config::Get(Config::GFX_VR_ENABLE_OPENXR));
  }

#ifdef ENABLE_VR
  if (IsHotkey(HK_VR_RESET_POSITION))
  {
    if (VR::g_openxr)
      VR::g_openxr->RequestRecenter();
  }
#endif

  if (IsHotkey(HK_VR_DECREASE_UNITS_PER_METER))
  {
    const float v = std::max(Config::GFX_VR_UNITS_PER_METER_MIN,
                             Config::Get(Config::GFX_VR_UNITS_PER_METER) -
                                 Config::GFX_VR_UNITS_PER_METER_STEP);
    Config::SetCurrent(Config::GFX_VR_UNITS_PER_METER, v);
  }
  if (IsHotkey(HK_VR_INCREASE_UNITS_PER_METER))
  {
    const float v = std::min(Config::GFX_VR_UNITS_PER_METER_MAX,
                             Config::Get(Config::GFX_VR_UNITS_PER_METER) +
                                 Config::GFX_VR_UNITS_PER_METER_STEP);
    Config::SetCurrent(Config::GFX_VR_UNITS_PER_METER, v);
  }

  if (IsHotkey(HK_VR_DECREASE_LEAN_BACK_ANGLE))
  {
    const float v = std::max(Config::GFX_VR_LEAN_BACK_ANGLE_MIN,
                             Config::Get(Config::GFX_VR_LEAN_BACK_ANGLE) -
                                 Config::GFX_VR_LEAN_BACK_ANGLE_STEP);
    Config::SetCurrent(Config::GFX_VR_LEAN_BACK_ANGLE, v);
  }
  if (IsHotkey(HK_VR_INCREASE_LEAN_BACK_ANGLE))
  {
    const float v = std::min(Config::GFX_VR_LEAN_BACK_ANGLE_MAX,
                             Config::Get(Config::GFX_VR_LEAN_BACK_ANGLE) +
                                 Config::GFX_VR_LEAN_BACK_ANGLE_STEP);
    Config::SetCurrent(Config::GFX_VR_LEAN_BACK_ANGLE, v);
  }

  if (IsHotkey(HK_VR_TOGGLE_ENABLE_CAMERA_FORWARD))
  {
    Config::SetCurrent(Config::GFX_VR_ENABLE_CAMERA_FORWARD,
                       !Config::Get(Config::GFX_VR_ENABLE_CAMERA_FORWARD));
  }
  if (IsHotkey(HK_VR_DECREASE_CAMERA_FORWARD))
  {
    const float v = std::max(Config::GFX_VR_CAMERA_FORWARD_MIN,
                             Config::Get(Config::GFX_VR_CAMERA_FORWARD) -
                                 Config::GFX_VR_CAMERA_FORWARD_STEP);
    Config::SetCurrent(Config::GFX_VR_CAMERA_FORWARD, v);
  }
  if (IsHotkey(HK_VR_INCREASE_CAMERA_FORWARD))
  {
    const float v = std::min(Config::GFX_VR_CAMERA_FORWARD_MAX,
                             Config::Get(Config::GFX_VR_CAMERA_FORWARD) +
                                 Config::GFX_VR_CAMERA_FORWARD_STEP);
    Config::SetCurrent(Config::GFX_VR_CAMERA_FORWARD, v);
  }

  if (IsHotkey(HK_VR_TOGGLE_ENABLE_CAMERA_HEIGHT))
  {
    Config::SetCurrent(Config::GFX_VR_ENABLE_CAMERA_HEIGHT,
                       !Config::Get(Config::GFX_VR_ENABLE_CAMERA_HEIGHT));
  }
  if (IsHotkey(HK_VR_DECREASE_CAMERA_HEIGHT))
  {
    const float v = std::max(Config::GFX_VR_CAMERA_HEIGHT_MIN,
                             Config::Get(Config::GFX_VR_CAMERA_HEIGHT) -
                                 Config::GFX_VR_CAMERA_HEIGHT_STEP);
    Config::SetCurrent(Config::GFX_VR_CAMERA_HEIGHT, v);
  }
  if (IsHotkey(HK_VR_INCREASE_CAMERA_HEIGHT))
  {
    const float v = std::min(Config::GFX_VR_CAMERA_HEIGHT_MAX,
                             Config::Get(Config::GFX_VR_CAMERA_HEIGHT) +
                                 Config::GFX_VR_CAMERA_HEIGHT_STEP);
    Config::SetCurrent(Config::GFX_VR_CAMERA_HEIGHT, v);
  }

  if (IsHotkey(HK_VR_TOGGLE_VIRTUAL_SCREEN))
  {
    Config::SetCurrent(Config::GFX_VR_VIRTUAL_SCREEN,
                       !Config::Get(Config::GFX_VR_VIRTUAL_SCREEN));
  }
  if (IsHotkey(HK_VR_DECREASE_SCREEN_DISTANCE))
  {
    const float v = std::max(Config::GFX_VR_SCREEN_DISTANCE_MIN,
                             Config::Get(Config::GFX_VR_SCREEN_DISTANCE) -
                                 Config::GFX_VR_SCREEN_DISTANCE_STEP);
    Config::SetCurrent(Config::GFX_VR_SCREEN_DISTANCE, v);
  }
  if (IsHotkey(HK_VR_INCREASE_SCREEN_DISTANCE))
  {
    const float v = std::min(Config::GFX_VR_SCREEN_DISTANCE_MAX,
                             Config::Get(Config::GFX_VR_SCREEN_DISTANCE) +
                                 Config::GFX_VR_SCREEN_DISTANCE_STEP);
    Config::SetCurrent(Config::GFX_VR_SCREEN_DISTANCE, v);
  }
  if (IsHotkey(HK_VR_DECREASE_SCREEN_SIZE))
  {
    const float v = std::max(Config::GFX_VR_SCREEN_SIZE_MIN,
                             Config::Get(Config::GFX_VR_SCREEN_SIZE) -
                                 Config::GFX_VR_SCREEN_SIZE_STEP);
    Config::SetCurrent(Config::GFX_VR_SCREEN_SIZE, v);
  }
  if (IsHotkey(HK_VR_INCREASE_SCREEN_SIZE))
  {
    const float v = std::min(Config::GFX_VR_SCREEN_SIZE_MAX,
                             Config::Get(Config::GFX_VR_SCREEN_SIZE) +
                                 Config::GFX_VR_SCREEN_SIZE_STEP);
    Config::SetCurrent(Config::GFX_VR_SCREEN_SIZE, v);
  }
  if (IsHotkey(HK_VR_DECREASE_SCREEN_CURVATURE))
  {
    const float v = std::max(Config::GFX_VR_HEAD_LOCKED_CURVATURE_MIN,
                             Config::Get(Config::GFX_VR_HEAD_LOCKED_CURVATURE) -
                                 Config::GFX_VR_HEAD_LOCKED_CURVATURE_STEP);
    Config::SetCurrent(Config::GFX_VR_HEAD_LOCKED_CURVATURE, v);
  }
  if (IsHotkey(HK_VR_INCREASE_SCREEN_CURVATURE))
  {
    const float v = std::min(Config::GFX_VR_HEAD_LOCKED_CURVATURE_MAX,
                             Config::Get(Config::GFX_VR_HEAD_LOCKED_CURVATURE) +
                                 Config::GFX_VR_HEAD_LOCKED_CURVATURE_STEP);
    Config::SetCurrent(Config::GFX_VR_HEAD_LOCKED_CURVATURE, v);
  }

  if (IsHotkey(HK_VR_TOGGLE_DONT_CLEAR_SCREEN))
  {
    Config::SetCurrent(Config::GFX_VR_DONT_CLEAR_SCREEN,
                       !Config::Get(Config::GFX_VR_DONT_CLEAR_SCREEN));
  }
  if (IsHotkey(HK_VR_TOGGLE_FORCE_VBI))
  {
    const int current_value =
        Config::NormalizeVRForcedVBIFrequency(Config::Get(Config::GFX_VR_FORCED_VBI_FREQUENCY));
    Config::SetCurrent(Config::GFX_VR_AUTO_VBI_FROM_HMD, false);
    Config::SetCurrent(Config::GFX_VR_FORCED_VBI_FREQUENCY,
                       current_value == Config::GFX_VR_FORCED_VBI_FREQUENCY_OFF ?
                           Config::GFX_VR_FORCED_VBI_FREQUENCY_AUTO :
                           Config::GFX_VR_FORCED_VBI_FREQUENCY_OFF);
  }
  if (IsHotkey(HK_VR_TOGGLE_REMOVE_CINEMATIC_BARS))
  {
    Config::SetCurrent(Config::GFX_VR_REMOVE_BARS,
                       !Config::Get(Config::GFX_VR_REMOVE_BARS));
  }

  // ---------- Android navigation ----------

  // A hold, so that an input shared with the game (a shoulder button) does not leave it by
  // accident. Fires once per hold.
  if (!IsHotkey(HK_ANDROID_RETURN_TO_MAIN_MENU, true))
  {
    s_return_menu_hold_ms = 0;
  }
  else if (s_return_menu_hold_ms < RETURN_MENU_HOLD_MS)
  {
    s_return_menu_hold_ms += poll_period_ms;
    if (s_return_menu_hold_ms >= RETURN_MENU_HOLD_MS)
      StopEmulation(system);
  }
}
}  // namespace HotkeyDispatcher
