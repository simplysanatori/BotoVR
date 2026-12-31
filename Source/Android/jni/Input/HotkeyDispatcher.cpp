// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "jni/Input/HotkeyDispatcher.h"

#include <algorithm>
#include <array>
#include <span>
#include <string>
#include <utility>

#include <fmt/format.h>

#include "Common/CommonTypes.h"
#include "Common/Config/Config.h"

#include "Core/Config/GraphicsSettings.h"
#include "Core/ConfigManager.h"
#include "Core/Core.h"
#include "Core/GameSettingScope.h"
#include "Core/HW/ProcessorInterface.h"
#include "Core/HotkeyManager.h"
#include "Core/System.h"

#include "VideoCommon/OnScreenDisplay.h"
#include "VideoCommon/ShaderHunter.h"
#include "VideoCommon/TextureElementManager.h"
#ifdef ENABLE_VR
#include "VideoCommon/FramebufferManager.h"
#include "VideoCommon/VR/OpenXRManager.h"
#include "VideoCommon/VideoConfig.h"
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

// These are DolphinQt/HotkeyScheduler.cpp's, with the same messages.

// A Wii U game's two screens. Saved, as the menu's.
void ToggleScreens(const Config::Info<bool>& setting, const char* name)
{
  const bool on = !Config::Get(setting);
  Core::QueueHostJob([&setting, on](Core::System&) {
    GameSettingScope::SetWhereItIs(setting, on, GameSettingScope::Store::VRFile);
  });
  OSD::AddMessage(fmt::format("{}: {}", name, on ? "On" : "Off"));
}

void ToggleSetting(const Config::Info<bool>& setting, const char* name)
{
  const bool on = !Config::Get(setting);
  Config::SetCurrent(setting, on);
  OSD::AddMessage(fmt::format("{}: {}", name, on ? "Enabled" : "Disabled"));
}

#ifdef ENABLE_VR
void ToggleImmersive(const Core::System& system)
{
  const OpenXRPresentationMode mode = Config::Get(Config::GFX_VR_PRESENTATION_MODE);
  const bool switchable =
      mode == OpenXRPresentationMode::Immersive || mode == OpenXRPresentationMode::StereoScreen;
  if (system.IsWiiU())
  {
    OSD::AddMessage("Immersive Mode: not in a Wii U game");
  }
  else if (!VR::g_openxr || !VR::g_openxr->GetSwapchain() || !switchable)
  {
    OSD::AddMessage("Immersive Mode: only while a game runs in the headset");
  }
  else if (VR::g_openxr->GetSwapchain()->HasFoveatedFramebuffers() ||
           (g_framebuffer_manager && g_framebuffer_manager->IsEFBFoveated()))
  {
    OSD::AddMessage("Immersive Mode: turn Foveated Rendering off to change it");
  }
  else
  {
    const bool to_screen = mode == OpenXRPresentationMode::Immersive;
    if (to_screen)
      VR::g_openxr->RequestFlatScreenReanchor();
    Config::SetCurrent(Config::GFX_VR_PRESENTATION_MODE, to_screen ?
                                                             OpenXRPresentationMode::StereoScreen :
                                                             OpenXRPresentationMode::Immersive);
    OSD::AddMessage(to_screen ? "Immersive Mode: Off" : "Immersive Mode: On");
  }
}
#endif

using Handling = ShaderHunter::HandlingType;

const char* HandlingName(Handling handling)
{
  switch (handling)
  {
  case Handling::Skip:
    return "Skip";
  case Handling::Screen:
    return "Screen";
  case Handling::ScreenPane:
    return "Screen Pane";
  case Handling::HeadLocked:
    return "Head Locked";
  case Handling::Fullscreen:
  case Handling::FullscreenMono:
    return "Fullscreen";
  case Handling::Flag:
    return "Flag";
  case Handling::UnitsPerMeter:
    return "Units Per Meter";
  case Handling::Passthrough:
    return "Passthrough";
  case Handling::CameraAnchor:
    return "Camera Anchor";
  case Handling::ControllerAnchor:
    return "Controller Anchor";
  default:
    return "Unknown";
  }
}

// What Cycle Handling goes through. A texture has no Flag.
constexpr std::array SHADER_HANDLINGS{
    Handling::Skip,        Handling::Screen,       Handling::HeadLocked,
    Handling::Fullscreen,  Handling::Flag,         Handling::UnitsPerMeter,
    Handling::Passthrough, Handling::CameraAnchor, Handling::ControllerAnchor};
constexpr std::array TEXTURE_HANDLINGS{Handling::Skip,          Handling::Screen,
                                       Handling::HeadLocked,    Handling::Fullscreen,
                                       Handling::UnitsPerMeter, Handling::Passthrough,
                                       Handling::CameraAnchor,  Handling::ControllerAnchor};

Handling NextHandling(std::span<const Handling> handlings, Handling current)
{
  const auto it = std::ranges::find(handlings, current);
  return it == handlings.end() || it + 1 == handlings.end() ? handlings.front() : *(it + 1);
}

const char* ShaderTypeName(ShaderHunter::ShaderType type)
{
  switch (type)
  {
  case ShaderHunter::ShaderType::Pixel:
    return "Pixel";
  case ShaderHunter::ShaderType::Vertex:
    return "Vertex";
  case ShaderHunter::ShaderType::Geometry:
    return "Geometry";
  default:
    return "Unknown";
  }
}

void ShowHash(const char* name, u64 hash)
{
  OSD::AddMessage(hash == 0 ? fmt::format("{}: (none)", name) :
                              fmt::format("{}: {:016x}", name, hash));
}

void HuntShaders()
{
  ShaderHunter& hunter = ShaderHunter::GetInstance();
  static Handling s_handling = Handling::Skip;

  if (IsHotkey(HK_VR_SHADER_TOGGLE_HUNTING))
  {
    const bool on = !hunter.IsEnabled();
    hunter.SetEnabled(on);
    OSD::AddMessage(fmt::format("Shader Hunting: {}", on ? "Enabled" : "Disabled"));
  }
  if (IsHotkey(HK_VR_SHADER_CYCLE_HUNTING_OPTION))
  {
    const bool pink = hunter.GetHuntingOption() == ShaderHunter::HuntingOption::Skip;
    hunter.SetHuntingOption(pink ? ShaderHunter::HuntingOption::Pink :
                                   ShaderHunter::HuntingOption::Skip);
    OSD::AddMessage(fmt::format("Hunting Option: {}", pink ? "Pink" : "Skip"));
  }
  if (IsHotkey(HK_VR_SHADER_CYCLE_TYPE))
  {
    hunter.SetActiveType(
        static_cast<ShaderHunter::ShaderType>((static_cast<int>(hunter.GetActiveType()) + 1) %
                                              static_cast<int>(ShaderHunter::ShaderType::Count)));
    OSD::AddMessage(fmt::format("Shader Type: {}", ShaderTypeName(hunter.GetActiveType())));
  }
  if (IsHotkey(HK_VR_SHADER_CYCLE_HANDLING))
  {
    s_handling = NextHandling(SHADER_HANDLINGS, s_handling);
    OSD::AddMessage(fmt::format("Override Handling: {}", HandlingName(s_handling)));
  }

  const bool previous = IsHotkey(HK_VR_SHADER_PREV);
  const bool next = IsHotkey(HK_VR_SHADER_NEXT);
  if (previous)
    hunter.PrevShader();
  if (next)
    hunter.NextShader();
  if (previous || next)
  {
    const char* const type = ShaderTypeName(hunter.GetActiveType());
    const int position = hunter.GetSelectedPosition();
    const int total = hunter.GetTotalCount();
    const u64 hash = hunter.GetSelectedHash();
    if (position < 0 || total <= 0 || hash == ~0ULL)
      OSD::AddMessage(fmt::format("Shader: {} (none)", type));
    else
      OSD::AddMessage(fmt::format("Shader: {} {:08x} ({}/{})", type, static_cast<u32>(hash),
                                  position + 1, total));
  }

  if (IsHotkey(HK_VR_SHADER_PREV_TEXTURE_HASH))
  {
    hunter.PrevTextureHash();
    ShowHash("Texture Hash", hunter.GetSelectedTextureHash());
  }
  if (IsHotkey(HK_VR_SHADER_NEXT_TEXTURE_HASH))
  {
    hunter.NextTextureHash();
    ShowHash("Texture Hash", hunter.GetSelectedTextureHash());
  }
  if (IsHotkey(HK_VR_SHADER_TOGGLE_TEXTURE_HASH))
  {
    const bool added = hunter.ToggleSelectedTextureHashFilter();
    const u64 hash = hunter.GetSelectedTextureHash();
    ShowHash(hash == 0 ? "Texture Hash" :
             added     ? "Texture Hash added" :
                         "Texture Hash removed",
             hash);
  }

  if (IsHotkey(HK_VR_SHADER_SAVE_OVERRIDE))
  {
    const std::string game_id = SConfig::GetInstance().GetGameID();
    if (game_id.empty())
      OSD::AddMessage("Save Shader Override: no game is running");
    else if (hunter.SaveSelectedShaderOverride(game_id, s_handling))
      OSD::AddMessage(
          fmt::format("Saved {} shader override to {}.ini", HandlingName(s_handling), game_id));
    else
      OSD::AddMessage("Save Shader Override: no shader selected");
  }
}

void HuntTextures()
{
  TextureElementManager& hunter = TextureElementManager::GetInstance();
  static Handling s_handling = Handling::Skip;

  if (IsHotkey(HK_VR_TEXTURE_TOGGLE_HUNTING))
  {
    const bool on = !hunter.IsHunterActive();
    hunter.SetHunterActive(on);
    OSD::AddMessage(fmt::format("Texture Hunting: {}", on ? "Enabled" : "Disabled"));
  }
  if (IsHotkey(HK_VR_TEXTURE_CYCLE_HUNTING_OPTION))
  {
    const bool pink = !hunter.IsPreviewPink();
    hunter.SetPreviewPink(pink);
    OSD::AddMessage(fmt::format("Texture Hunting Option: {}", pink ? "Pink" : "Skip"));
  }
  if (IsHotkey(HK_VR_TEXTURE_CYCLE_HANDLING))
  {
    s_handling = NextHandling(TEXTURE_HANDLINGS, s_handling);
    OSD::AddMessage(fmt::format("Texture Override Handling: {}", HandlingName(s_handling)));
  }
  if (IsHotkey(HK_VR_TEXTURE_PREV))
  {
    hunter.PrevTexture();
    ShowHash("Texture", hunter.GetSelectedTextureHash());
  }
  if (IsHotkey(HK_VR_TEXTURE_NEXT))
  {
    hunter.NextTexture();
    ShowHash("Texture", hunter.GetSelectedTextureHash());
  }
  if (IsHotkey(HK_VR_TEXTURE_SAVE_OVERRIDE))
  {
    const std::string game_id = SConfig::GetInstance().GetGameID();
    if (game_id.empty())
      OSD::AddMessage("Save Texture Override: no game is running");
    else if (hunter.SaveSelectedTextureOverride(game_id, s_handling))
      OSD::AddMessage(
          fmt::format("Saved {} texture override to {}.ini", HandlingName(s_handling), game_id));
    else
      OSD::AddMessage("Save Texture Override: no texture selected");
  }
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
      HK_VR_TOGGLE_CAMERA_ANCHOR,
      HK_VR_TOGGLE_CONTROLLER_ANCHOR,
      HK_VR_TOGGLE_IMMERSIVE_STEREO_SCREEN,
      HK_VR_SWAP_SCREENS,
      HK_VR_HIDE_SECONDARY_SCREEN,
      HK_VR_SHADER_TOGGLE_HUNTING,
      HK_VR_SHADER_CYCLE_HUNTING_OPTION,
      HK_VR_SHADER_CYCLE_TYPE,
      HK_VR_SHADER_CYCLE_HANDLING,
      HK_VR_SHADER_PREV,
      HK_VR_SHADER_NEXT,
      HK_VR_SHADER_PREV_TEXTURE_HASH,
      HK_VR_SHADER_NEXT_TEXTURE_HASH,
      HK_VR_SHADER_TOGGLE_TEXTURE_HASH,
      HK_VR_SHADER_SAVE_OVERRIDE,
      HK_VR_TEXTURE_TOGGLE_HUNTING,
      HK_VR_TEXTURE_CYCLE_HUNTING_OPTION,
      HK_VR_TEXTURE_CYCLE_HANDLING,
      HK_VR_TEXTURE_PREV,
      HK_VR_TEXTURE_NEXT,
      HK_VR_TEXTURE_SAVE_OVERRIDE,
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

  if (IsHotkey(HK_VR_TOGGLE_CAMERA_ANCHOR))
    ToggleSetting(Config::GFX_VR_ENABLE_CAMERA_ANCHOR, "Camera Anchor");
  if (IsHotkey(HK_VR_TOGGLE_CONTROLLER_ANCHOR))
    ToggleSetting(Config::GFX_VR_ENABLE_CONTROLLER_ANCHOR, "Controller Anchor");
#ifdef ENABLE_VR
  if (IsHotkey(HK_VR_TOGGLE_IMMERSIVE_STEREO_SCREEN))
    ToggleImmersive(system);
#endif
  if (IsHotkey(HK_VR_SWAP_SCREENS) && system.IsWiiU())
    ToggleScreens(Config::GFX_VR_SWAP_SCREENS, "Swap Screens");
  if (IsHotkey(HK_VR_HIDE_SECONDARY_SCREEN) && system.IsWiiU())
    ToggleScreens(Config::GFX_VR_HIDE_SECONDARY_SCREEN, "Hide Secondary Screen");

  HuntShaders();
  HuntTextures();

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
