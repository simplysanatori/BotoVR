// Copyright 2008 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/ConfigManager.h"

#include <algorithm>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <variant>

#include <fmt/format.h>

#include "AudioCommon/AudioCommon.h"

#include "Common/CommonPaths.h"
#include "Common/CommonTypes.h"
#include "Common/Config/Config.h"
#include "Common/FileUtil.h"
#include "Common/IniFile.h"
#include "Common/Logging/Log.h"
#include "Common/MsgHandler.h"
#include "Common/StringUtil.h"

#include "Core/AchievementManager.h"
#include "Core/Boot/Boot.h"
#include "Core/Config/DefaultLocale.h"
#include "Core/Config/GraphicsSettings.h"
#include "Core/Config/MainSettings.h"
#include "Core/Config/SYSCONFSettings.h"
#include "Core/ConfigLoaders/GameConfigLoader.h"
#include "Core/Core.h"
#include "Core/DolphinAnalytics.h"
#include "Core/FifoPlayer/FifoDataFile.h"
#include "Core/GameMods/N64Codes.h"
#include "Core/GameSettingScope.h"
#include "Core/HLE/HLE.h"
#include "Core/HW/DVD/DVDInterface.h"
#include "Core/HW/EXI/EXI_Device.h"
#include "Core/HW/GCKeyboard.h"
#include "Core/HW/GCPad.h"
#include "Core/HW/SI/SI.h"
#include "Core/HW/SI/SI_Device.h"
#include "Core/HW/Wiimote.h"
#include "Core/Host.h"
#include "Core/IOS/ES/ES.h"
#include "Core/IOS/ES/Formats.h"
#include "Core/Movie.h"
#include "Core/N64/N64Library.h"
#include "Core/NetPlayProto.h"
#include "Core/PatchEngine.h"
#include "Core/PowerPC/PPCSymbolDB.h"
#include "Core/System.h"
#include "Core/TitleDatabase.h"
#include "Core/WC24PatchEngine.h"
#include "Core/WiiU/WiiUGameInfo.h"
#include "Core/WiiU/WiiULibrary.h"
#include "Core/WiiU/WiiUPacks.h"

#include "VideoCommon/HiresTextures.h"
#include "VideoCommon/VR/eye_foveation.h"
#include "VideoCommon/VideoConfig.h"

#include "DiscIO/Enums.h"
#include "DiscIO/Volume.h"
#include "DiscIO/VolumeWad.h"

namespace
{
using VRSettingMap = std::map<std::string, std::string, Common::CaseInsensitiveLess>;
using VRSettingSet = std::set<std::string, Common::CaseInsensitiveLess>;

static VRSettingSet s_applied_vr_settings;
// In the player's file for the running game only.
static VRSettingSet s_own_vr_settings;

static std::string GetSysVRGameINIPath(const std::string& filename)
{
  return File::GetSysDirectory() + GAMESETTINGSVR_DIR DIR_SEP + filename;
}

static void MergeVRSettingsFromINIFile(VRSettingMap* values, const std::string& path)
{
  std::ifstream file(path);
  if (!file.is_open())
    return;

  bool in_vr_section = false;
  std::string line;
  while (std::getline(file, line))
  {
    if (!line.empty() && line.back() == '\r')
      line.pop_back();

    const std::string_view trimmed = StripWhitespace(line);
    if (trimmed.empty())
      continue;

    if (!trimmed.empty() && trimmed.front() == '[')
    {
      if (GameSettingScope::IsVRSectionHeader(trimmed))
      {
        in_vr_section = true;
        continue;
      }

      if (in_vr_section)
        break;
    }

    if (!in_vr_section)
      continue;

    if (trimmed.front() == '#' || trimmed.front() == ';' || trimmed.front() == '$' ||
        trimmed.front() == '*')
    {
      continue;
    }

    std::string key;
    std::string value;
    Common::IniFile::ParseLine(trimmed, &key, &value);
    if (!key.empty())
      values->insert_or_assign(std::move(key), std::move(value));
  }
}

// bundled_only: the keys set by a bundled (Sys) profile and by none of the user's files.
static VRSettingMap LoadVRSettingsFromINI(std::string_view game_id, std::optional<u16> revision,
                                          VRSettingSet* bundled_only = nullptr)
{
  VRSettingMap values;

  if (game_id.empty() || game_id == DEFAULT_GAME_ID)
    return values;

  for (const std::string& filename : ConfigLoaders::GetGameIniFilenames(game_id, revision))
    MergeVRSettingsFromINIFile(&values, GetSysVRGameINIPath(filename));

  VRSettingMap user_values;
  for (const std::string& filename : ConfigLoaders::GetGameIniFilenames(game_id, revision))
    MergeVRSettingsFromINIFile(&user_values, File::GetUserPath(D_GAMESETTINGSVR_IDX) + filename);

  if (bundled_only)
  {
    for (const auto& [key, value] : values)
    {
      if (!user_values.contains(key))
        bundled_only->insert(key);
    }
  }

  for (auto& [key, value] : user_values)
    values.insert_or_assign(key, std::move(value));

  return values;
}

// The player's files for this game only, the first of them the one to write to.
static std::vector<std::string> GetOwnVRINIPaths(std::string_view game_id,
                                                 std::optional<u16> revision)
{
  const std::string directory = File::GetUserPath(D_GAMESETTINGSVR_IDX);
  std::vector<std::string> paths;
  if (revision)
  {
    std::string path = fmt::format("{}{}r{}.ini", directory, game_id, *revision);
    if (File::Exists(path))
      paths.push_back(std::move(path));
  }
  paths.push_back(fmt::format("{}{}.ini", directory, game_id));
  return paths;
}

static VRSettingSet LoadOwnVRSettingKeys(std::string_view game_id, std::optional<u16> revision)
{
  VRSettingSet keys;
  if (game_id.empty() || game_id == DEFAULT_GAME_ID)
    return keys;
  VRSettingMap values;
  for (const std::string& path : GetOwnVRINIPaths(game_id, revision))
    MergeVRSettingsFromINIFile(&values, path);
  for (const auto& [key, value] : values)
    keys.insert(key == "ARMode" ? "Passthrough" : key);
  return keys;
}

template <typename T>
static void ClearAppliedVRSetting(const char* key, const Config::Info<T>& info)
{
  if (s_applied_vr_settings.erase(key) > 0)
    Config::DeleteKey(Config::LayerType::CurrentRun, info);
}

static void ClearAppliedVRSettings()
{
  ClearAppliedVRSetting("EnableOpenXR", Config::GFX_VR_ENABLE_OPENXR);
  ClearAppliedVRSetting("FlatScreen", Config::GFX_VR_FLAT_SCREEN);
  ClearAppliedVRSetting("StereoScreen", Config::GFX_VR_STEREO_SCREEN);
  ClearAppliedVRSetting("PresentationMode", Config::GFX_VR_PRESENTATION_MODE);
  ClearAppliedVRSetting("UnitsPerMeter", Config::GFX_VR_UNITS_PER_METER);
  ClearAppliedVRSetting("StereoSeparation", Config::GFX_VR_STEREO_SEPARATION);
  ClearAppliedVRSetting("EnableLeanBackAngle", Config::GFX_VR_ENABLE_LEAN_BACK_ANGLE);
  ClearAppliedVRSetting("LeanBackAngle", Config::GFX_VR_LEAN_BACK_ANGLE);
  ClearAppliedVRSetting("EnableCameraForward", Config::GFX_VR_ENABLE_CAMERA_FORWARD);
  ClearAppliedVRSetting("CameraForward", Config::GFX_VR_CAMERA_FORWARD);
  ClearAppliedVRSetting("EnableCameraHeight", Config::GFX_VR_ENABLE_CAMERA_HEIGHT);
  ClearAppliedVRSetting("CameraHeight", Config::GFX_VR_CAMERA_HEIGHT);
  ClearAppliedVRSetting("EnableCameraAnchor", Config::GFX_VR_ENABLE_CAMERA_ANCHOR);
  ClearAppliedVRSetting("CameraAnchorSmoothing", Config::GFX_VR_CAMERA_ANCHOR_SMOOTHING);
  ClearAppliedVRSetting("EnableControllerAnchor", Config::GFX_VR_ENABLE_CONTROLLER_ANCHOR);
  ClearAppliedVRSetting("VirtualScreen", Config::GFX_VR_VIRTUAL_SCREEN);
  ClearAppliedVRSetting("ScreenDistance", Config::GFX_VR_SCREEN_DISTANCE);
  ClearAppliedVRSetting("ScreenSize", Config::GFX_VR_SCREEN_SIZE);
  ClearAppliedVRSetting("PointerTopYawRange", Config::GFX_VR_POINTER_TOP_YAW_RANGE);
  ClearAppliedVRSetting("PointerTopPitchRange", Config::GFX_VR_POINTER_TOP_PITCH_RANGE);
  ClearAppliedVRSetting("PointerTopBarElevation", Config::GFX_VR_POINTER_TOP_BAR_ELEVATION);
  ClearAppliedVRSetting("PointerBottomYawRange", Config::GFX_VR_POINTER_BOTTOM_YAW_RANGE);
  ClearAppliedVRSetting("PointerBottomPitchRange", Config::GFX_VR_POINTER_BOTTOM_PITCH_RANGE);
  ClearAppliedVRSetting("PointerBottomBarElevation", Config::GFX_VR_POINTER_BOTTOM_BAR_ELEVATION);
  ClearAppliedVRSetting("ScreenCurve", Config::GFX_VR_SCREEN_CURVE);
  ClearAppliedVRSetting("ScreenLayout", Config::GFX_VR_SCREEN_LAYOUT);
  ClearAppliedVRSetting("ScreenGap", Config::GFX_VR_SCREEN_GAP);
  ClearAppliedVRSetting("SecondaryScreenSize", Config::GFX_VR_SECONDARY_SCREEN_SIZE);
  ClearAppliedVRSetting("WristScreenSize", Config::GFX_VR_WRIST_SCREEN_SIZE);
  ClearAppliedVRSetting("WristScreenOpacity", Config::GFX_VR_WRIST_SCREEN_OPACITY);
  ClearAppliedVRSetting("WristScreenAngle", Config::GFX_VR_WRIST_SCREEN_ANGLE);
  ClearAppliedVRSetting("WristScreenArm", Config::GFX_VR_WRIST_SCREEN_ARM);
  ClearAppliedVRSetting("MotionControls", Config::GFX_VR_MOTION_CONTROLS);
  ClearAppliedVRSetting("TouchpadTouch", Config::GFX_VR_TOUCHPAD_TOUCH);
  ClearAppliedVRSetting("TouchpadSide", Config::GFX_VR_TOUCHPAD_SIDE);
  ClearAppliedVRSetting("TouchpadTouchLeft", Config::GFX_VR_TOUCHPAD_TOUCH_LEFT);
  ClearAppliedVRSetting("PointerDot", Config::GFX_VR_POINTER_DOT);
  ClearAppliedVRSetting("TouchpadRecentreAtEdge", Config::GFX_VR_TOUCHPAD_RECENTRE);
  ClearAppliedVRSetting("DetachScreens", Config::GFX_VR_DETACH_SCREENS);
  ClearAppliedVRSetting("SwapScreens", Config::GFX_VR_SWAP_SCREENS);
  ClearAppliedVRSetting("HideSecondaryScreen", Config::GFX_VR_HIDE_SECONDARY_SCREEN);
  ClearAppliedVRSetting("GazeDimSecondary", Config::GFX_VR_GAZE_DIM_SECONDARY);
  ClearAppliedVRSetting("GazeDimAmount", Config::GFX_VR_GAZE_DIM_AMOUNT);
  ClearAppliedVRSetting("ScreenDepth", Config::GFX_VR_SCREEN_DEPTH);
  ClearAppliedVRSetting("3DConversion", Config::GFX_VR_3D_CONVERSION);
  ClearAppliedVRSetting("ScreenHudDepth", Config::GFX_VR_SCREEN_HUD_DEPTH);
  ClearAppliedVRSetting("LayerSeparation", Config::GFX_VR_LAYER_SEPARATION);
  ClearAppliedVRSetting("WindowParallax", Config::GFX_VR_WINDOW_PARALLAX);
  ClearAppliedVRSetting("MotionClarity", Config::GFX_VR_MOTION_CLARITY);
  ClearAppliedVRSetting("RequestedRefreshRate", Config::GFX_VR_REQUESTED_REFRESH_RATE);
  ClearAppliedVRSetting("HeadLockedCurvature", Config::GFX_VR_HEAD_LOCKED_CURVATURE);
  ClearAppliedVRSetting("DontClearScreen", Config::GFX_VR_DONT_CLEAR_SCREEN);
  ClearAppliedVRSetting("LoadCustomShaders", Config::GFX_VR_LOAD_CUSTOM_SHADERS);
  ClearAppliedVRSetting("DisableCPUCull", Config::GFX_VR_DISABLE_CPU_CULL);
  ClearAppliedVRSetting("HeadCPUCull", Config::GFX_VR_HEAD_CPU_CULL);
  ClearAppliedVRSetting("WiimoteMotionModel", Config::GFX_VR_WIIMOTE_MOTION_MODEL);
  ClearAppliedVRSetting("WiimoteMotionPitch", Config::GFX_VR_WIIMOTE_MOTION_PITCH);
  ClearAppliedVRSetting("GazeRamCopies", Config::GFX_VR_GAZE_RAM_COPIES);
  ClearAppliedVRSetting("PerEyeScreenCopies", Config::GFX_VR_PER_EYE_SCREEN_COPIES);
  ClearAppliedVRSetting("MirrorView", Config::GFX_VR_MIRROR_VIEW);
  ClearAppliedVRSetting("ReferenceSpaceMode", Config::GFX_VR_REFERENCE_SPACE_MODE);
  ClearAppliedVRSetting("TrackingMode", Config::GFX_VR_TRACKING_MODE);
  ClearAppliedVRSetting("UseOpenXRPlaySpaceCenter", Config::GFX_VR_USE_OPENXR_PLAY_SPACE_CENTER);
  ClearAppliedVRSetting("EagerHeartbeat", Config::GFX_VR_EAGER_HEARTBEAT);
  ClearAppliedVRSetting("DynamicResolution", Config::GFX_VR_DYNAMIC_RESOLUTION);
  ClearAppliedVRSetting("AsyncEFBCopies", Config::GFX_VR_ASYNC_EFB_COPIES);
  ClearAppliedVRSetting("NonBlockingPerfQueries", Config::GFX_VR_NON_BLOCKING_PERF_QUERIES);
  ClearAppliedVRSetting("SkipOverwrittenClears", Config::GFX_VR_SKIP_OVERWRITTEN_CLEARS);
  ClearAppliedVRSetting("SplitGpuWork", Config::GFX_VR_SPLIT_GPU_WORK);
  ClearAppliedVRSetting("ForcedVBIFrequency", Config::GFX_VR_FORCED_VBI_FREQUENCY);
  ClearAppliedVRSetting("AutoVBIFromHMD", Config::GFX_VR_AUTO_VBI_FROM_HMD);
  ClearAppliedVRSetting("ExactScreenDepth", Config::GFX_VR_EXACT_SCREEN_DEPTH);
  ClearAppliedVRSetting("AutoNativeEfbEffects", Config::GFX_VR_AUTO_NATIVE_EFB_EFFECTS);
  ClearAppliedVRSetting("HudThickness", Config::GFX_VR_HUD_THICKNESS);
  ClearAppliedVRSetting("RemoveCinematicBars", Config::GFX_VR_REMOVE_BARS);
  ClearAppliedVRSetting("FrameSizeFromXFB", Config::GFX_VR_FRAME_SIZE_FROM_XFB);
  ClearAppliedVRSetting("SmallViewportsOnScreen", Config::GFX_VR_PANES_ON_SCREEN);
  ClearAppliedVRSetting("DetectRenderTargets", Config::GFX_VR_DETECT_RENDER_TARGETS);
  ClearAppliedVRSetting("OrthoScissorFix", Config::GFX_VR_ORTHO_SCISSOR_FIX);
  ClearAppliedVRSetting("DetectSkybox", Config::GFX_VR_DETECT_SKYBOX);
  ClearAppliedVRSetting("SkipBackgroundFill", Config::GFX_VR_SKIP_BACKGROUND_FILL);
  ClearAppliedVRSetting("DolphinXRRenderFixes", Config::GFX_VR_DOLPHINXR_RENDER_FIXES);
  ClearAppliedVRSetting("ScreenWhileZoomed", Config::GFX_VR_SCREEN_WHILE_ZOOMED);
  ClearAppliedVRSetting("MetroidThermalVisorFix", Config::GFX_VR_METROID_THERMAL_VISOR_FIX);
  ClearAppliedVRSetting("MetroidD3DThermalPaletteFix",
                        Config::GFX_VR_METROID_D3D_THERMAL_PALETTE_FIX);
  ClearAppliedVRSetting("ClearEFBCopies", Config::GFX_VR_CLEAR_EFB_COPIES);
  ClearAppliedVRSetting("Gamma", Config::GFX_VR_GAMMA);
  ClearAppliedVRSetting("UseVulkanMultiview", Config::GFX_VR_USE_VULKAN_MULTIVIEW);
  ClearAppliedVRSetting("AndroidDirectToHMD", Config::GFX_VR_ANDROID_DIRECT_TO_HMD);
  ClearAppliedVRSetting("ResolutionScale", Config::GFX_VR_RESOLUTION_SCALE);
  ClearAppliedVRSetting("FoveationLevel", Config::GFX_VR_FOVEATION_LEVEL);
  ClearAppliedVRSetting("DynamicFoveation", Config::GFX_VR_FOVEATION_DYNAMIC);
  ClearAppliedVRSetting("FoveateEFB", Config::GFX_VR_EFB_FOVEATION);
  ClearAppliedVRSetting("SmartFoveateEFB", Config::GFX_VR_SMART_EFB_FOVEATION);
  ClearAppliedVRSetting("EyeTrackedFoveation", Config::GFX_VR_EYE_TRACKED_FOVEATION);
  ClearAppliedVRSetting("FoveationInnerRing", Config::GFX_VR_FOVEATION_INNER_RING);
  ClearAppliedVRSetting("FoveationMiddleRing", Config::GFX_VR_FOVEATION_MIDDLE_RING);
  ClearAppliedVRSetting("FoveationMiddleRate", Config::GFX_VR_FOVEATION_MIDDLE_RATE);
  ClearAppliedVRSetting("FoveationOuterRate", Config::GFX_VR_FOVEATION_OUTER_RATE);
  ClearAppliedVRSetting("Passthrough", Config::GFX_VR_PASSTHROUGH);
  ClearAppliedVRSetting("Background", Config::GFX_VR_BACKGROUND);
  ClearAppliedVRSetting("ChromaKeyColor", Config::GFX_VR_CHROMA_KEY_COLOR);
  ClearAppliedVRSetting("SuperResolution", Config::GFX_VR_SUPER_RESOLUTION);
  ClearAppliedVRSetting("SuperResolutionSharpness", Config::GFX_VR_SUPER_RESOLUTION_SHARPNESS);
  ClearAppliedVRSetting("FrameGeneration", Config::GFX_VR_FRAME_GEN);
  ClearAppliedVRSetting("FrameGenerationFlowScale", Config::GFX_VR_FRAME_GEN_FLOW);
  ClearAppliedVRSetting("ARMode", Config::GFX_VR_PASSTHROUGH);
  ClearAppliedVRSetting("PassthroughRemoveBlackBackground",
                        Config::GFX_VR_PASSTHROUGH_REMOVE_BLACK_BG);
  ClearAppliedVRSetting("PassthroughRemoveBlackEFBClears",
                        Config::GFX_VR_PASSTHROUGH_REMOVE_BLACK_CLEARS);
  ClearAppliedVRSetting("PassthroughSceneOpacity", Config::GFX_VR_PASSTHROUGH_SCENE_OPACITY);
  ClearAppliedVRSetting("PassthroughCoverageMode", Config::GFX_VR_PASSTHROUGH_COVERAGE_MODE);
}

template <typename T>
static void ApplyVRSetting(const VRSettingMap& values, const char* key, const Config::Info<T>& info)
{
  const auto it = values.find(key);
  if (it == values.end())
    return;

  T parsed_value{};
  if (TryParse(it->second, &parsed_value))
  {
    Config::SetCurrent(info, parsed_value);
    s_applied_vr_settings.insert(key);
  }
  else
    Config::DeleteKey(Config::LayerType::CurrentRun, info);
}

static void ApplyGameVRConfigOverrides(std::string_view game_id, std::optional<u16> revision)
{
  const Config::ConfigChangeCallbackGuard guard;
  ClearAppliedVRSettings();
  s_own_vr_settings = LoadOwnVRSettingKeys(game_id, revision);
  VRSettingSet bundled_only;
  VRSettingMap values = LoadVRSettingsFromINI(game_id, revision, &bundled_only);

  ApplyVRSetting(values, "EnableOpenXR", Config::GFX_VR_ENABLE_OPENXR);
  ApplyVRSetting(values, "FlatScreen", Config::GFX_VR_FLAT_SCREEN);
  ApplyVRSetting(values, "StereoScreen", Config::GFX_VR_STEREO_SCREEN);
  ApplyVRSetting(values, "PresentationMode", Config::GFX_VR_PRESENTATION_MODE);
  ApplyVRSetting(values, "UnitsPerMeter", Config::GFX_VR_UNITS_PER_METER);
  ApplyVRSetting(values, "StereoSeparation", Config::GFX_VR_STEREO_SEPARATION);
  ApplyVRSetting(values, "EnableLeanBackAngle", Config::GFX_VR_ENABLE_LEAN_BACK_ANGLE);
  ApplyVRSetting(values, "LeanBackAngle", Config::GFX_VR_LEAN_BACK_ANGLE);
  ApplyVRSetting(values, "EnableCameraForward", Config::GFX_VR_ENABLE_CAMERA_FORWARD);
  ApplyVRSetting(values, "CameraForward", Config::GFX_VR_CAMERA_FORWARD);
  ApplyVRSetting(values, "EnableCameraHeight", Config::GFX_VR_ENABLE_CAMERA_HEIGHT);
  ApplyVRSetting(values, "CameraHeight", Config::GFX_VR_CAMERA_HEIGHT);
  ApplyVRSetting(values, "EnableCameraAnchor", Config::GFX_VR_ENABLE_CAMERA_ANCHOR);
  ApplyVRSetting(values, "CameraAnchorSmoothing", Config::GFX_VR_CAMERA_ANCHOR_SMOOTHING);
  ApplyVRSetting(values, "EnableControllerAnchor", Config::GFX_VR_ENABLE_CONTROLLER_ANCHOR);
  ApplyVRSetting(values, "VirtualScreen", Config::GFX_VR_VIRTUAL_SCREEN);
  ApplyVRSetting(values, "ScreenDistance", Config::GFX_VR_SCREEN_DISTANCE);
  ApplyVRSetting(values, "ScreenSize", Config::GFX_VR_SCREEN_SIZE);
  ApplyVRSetting(values, "PointerTopYawRange", Config::GFX_VR_POINTER_TOP_YAW_RANGE);
  ApplyVRSetting(values, "PointerTopPitchRange", Config::GFX_VR_POINTER_TOP_PITCH_RANGE);
  ApplyVRSetting(values, "PointerTopBarElevation", Config::GFX_VR_POINTER_TOP_BAR_ELEVATION);
  ApplyVRSetting(values, "PointerBottomYawRange", Config::GFX_VR_POINTER_BOTTOM_YAW_RANGE);
  ApplyVRSetting(values, "PointerBottomPitchRange", Config::GFX_VR_POINTER_BOTTOM_PITCH_RANGE);
  ApplyVRSetting(values, "PointerBottomBarElevation", Config::GFX_VR_POINTER_BOTTOM_BAR_ELEVATION);
  ApplyVRSetting(values, "ScreenCurve", Config::GFX_VR_SCREEN_CURVE);
  ApplyVRSetting(values, "ScreenLayout", Config::GFX_VR_SCREEN_LAYOUT);
  ApplyVRSetting(values, "ScreenGap", Config::GFX_VR_SCREEN_GAP);
  ApplyVRSetting(values, "SecondaryScreenSize", Config::GFX_VR_SECONDARY_SCREEN_SIZE);
  ApplyVRSetting(values, "WristScreenSize", Config::GFX_VR_WRIST_SCREEN_SIZE);
  ApplyVRSetting(values, "WristScreenOpacity", Config::GFX_VR_WRIST_SCREEN_OPACITY);
  ApplyVRSetting(values, "WristScreenAngle", Config::GFX_VR_WRIST_SCREEN_ANGLE);
  ApplyVRSetting(values, "WristScreenArm", Config::GFX_VR_WRIST_SCREEN_ARM);
  ApplyVRSetting(values, "MotionControls", Config::GFX_VR_MOTION_CONTROLS);
  ApplyVRSetting(values, "TouchpadTouch", Config::GFX_VR_TOUCHPAD_TOUCH);
  ApplyVRSetting(values, "TouchpadSide", Config::GFX_VR_TOUCHPAD_SIDE);
  ApplyVRSetting(values, "TouchpadTouchLeft", Config::GFX_VR_TOUCHPAD_TOUCH_LEFT);
  ApplyVRSetting(values, "PointerDot", Config::GFX_VR_POINTER_DOT);
  ApplyVRSetting(values, "TouchpadRecentreAtEdge", Config::GFX_VR_TOUCHPAD_RECENTRE);
  ApplyVRSetting(values, "DetachScreens", Config::GFX_VR_DETACH_SCREENS);
  ApplyVRSetting(values, "SwapScreens", Config::GFX_VR_SWAP_SCREENS);
  ApplyVRSetting(values, "HideSecondaryScreen", Config::GFX_VR_HIDE_SECONDARY_SCREEN);
  ApplyVRSetting(values, "GazeDimSecondary", Config::GFX_VR_GAZE_DIM_SECONDARY);
  ApplyVRSetting(values, "GazeDimAmount", Config::GFX_VR_GAZE_DIM_AMOUNT);
  ApplyVRSetting(values, "ScreenDepth", Config::GFX_VR_SCREEN_DEPTH);
  ApplyVRSetting(values, "3DConversion", Config::GFX_VR_3D_CONVERSION);
  ApplyVRSetting(values, "ScreenHudDepth", Config::GFX_VR_SCREEN_HUD_DEPTH);
  ApplyVRSetting(values, "LayerSeparation", Config::GFX_VR_LAYER_SEPARATION);
  ApplyVRSetting(values, "WindowParallax", Config::GFX_VR_WINDOW_PARALLAX);
  ApplyVRSetting(values, "MotionClarity", Config::GFX_VR_MOTION_CLARITY);
  ApplyVRSetting(values, "RequestedRefreshRate", Config::GFX_VR_REQUESTED_REFRESH_RATE);
  ApplyVRSetting(values, "HeadLockedCurvature", Config::GFX_VR_HEAD_LOCKED_CURVATURE);
  ApplyVRSetting(values, "DontClearScreen", Config::GFX_VR_DONT_CLEAR_SCREEN);
  ApplyVRSetting(values, "LoadCustomShaders", Config::GFX_VR_LOAD_CUSTOM_SHADERS);
  ApplyVRSetting(values, "DisableCPUCull", Config::GFX_VR_DISABLE_CPU_CULL);
  ApplyVRSetting(values, "HeadCPUCull", Config::GFX_VR_HEAD_CPU_CULL);
  ApplyVRSetting(values, "WiimoteMotionModel", Config::GFX_VR_WIIMOTE_MOTION_MODEL);
  ApplyVRSetting(values, "WiimoteMotionPitch", Config::GFX_VR_WIIMOTE_MOTION_PITCH);
  ApplyVRSetting(values, "GazeRamCopies", Config::GFX_VR_GAZE_RAM_COPIES);
  ApplyVRSetting(values, "PerEyeScreenCopies", Config::GFX_VR_PER_EYE_SCREEN_COPIES);
  ApplyVRSetting(values, "MirrorView", Config::GFX_VR_MIRROR_VIEW);
  ApplyVRSetting(values, "ReferenceSpaceMode", Config::GFX_VR_REFERENCE_SPACE_MODE);
  ApplyVRSetting(values, "TrackingMode", Config::GFX_VR_TRACKING_MODE);
  ApplyVRSetting(values, "UseOpenXRPlaySpaceCenter", Config::GFX_VR_USE_OPENXR_PLAY_SPACE_CENTER);
  ApplyVRSetting(values, "EagerHeartbeat", Config::GFX_VR_EAGER_HEARTBEAT);
  ApplyVRSetting(values, "DynamicResolution", Config::GFX_VR_DYNAMIC_RESOLUTION);
  ApplyVRSetting(values, "AsyncEFBCopies", Config::GFX_VR_ASYNC_EFB_COPIES);
  ApplyVRSetting(values, "NonBlockingPerfQueries", Config::GFX_VR_NON_BLOCKING_PERF_QUERIES);
  ApplyVRSetting(values, "SkipOverwrittenClears", Config::GFX_VR_SKIP_OVERWRITTEN_CLEARS);
  ApplyVRSetting(values, "SplitGpuWork", Config::GFX_VR_SPLIT_GPU_WORK);
  const bool has_forced_vbi_frequency = values.find("ForcedVBIFrequency") != values.end();
  ApplyVRSetting(values, "ForcedVBIFrequency", Config::GFX_VR_FORCED_VBI_FREQUENCY);
  if (!has_forced_vbi_frequency)
    ApplyVRSetting(values, "AutoVBIFromHMD", Config::GFX_VR_AUTO_VBI_FROM_HMD);
#ifdef BOTOVR_STEAMVR
  // Immersive VR on the Frame needs Exact Screen Depth off and Auto-Exclude EFB Effects on by
  // default (GetVRExactScreenDepth). The bundled profiles' values for these two were not made on
  // the Frame, so in Immersive VR only the player's own values (GFX.ini, the game's settings, a
  // user GameSettingsVR file) replace that default.
  if (Config::Get(Config::GFX_VR_PRESENTATION_MODE) == OpenXRPresentationMode::Immersive)
  {
    for (const char* key : {"ExactScreenDepth", "AutoNativeEfbEffects"})
    {
      if (bundled_only.contains(key))
        values.erase(key);
    }
  }
#endif
  ApplyVRSetting(values, "ExactScreenDepth", Config::GFX_VR_EXACT_SCREEN_DEPTH);
  ApplyVRSetting(values, "AutoNativeEfbEffects", Config::GFX_VR_AUTO_NATIVE_EFB_EFFECTS);
  ApplyVRSetting(values, "HudThickness", Config::GFX_VR_HUD_THICKNESS);
  ApplyVRSetting(values, "RemoveCinematicBars", Config::GFX_VR_REMOVE_BARS);
  ApplyVRSetting(values, "FrameSizeFromXFB", Config::GFX_VR_FRAME_SIZE_FROM_XFB);
  ApplyVRSetting(values, "SmallViewportsOnScreen", Config::GFX_VR_PANES_ON_SCREEN);
  ApplyVRSetting(values, "DetectRenderTargets", Config::GFX_VR_DETECT_RENDER_TARGETS);
  ApplyVRSetting(values, "OrthoScissorFix", Config::GFX_VR_ORTHO_SCISSOR_FIX);
  ApplyVRSetting(values, "DetectSkybox", Config::GFX_VR_DETECT_SKYBOX);
  ApplyVRSetting(values, "SkipBackgroundFill", Config::GFX_VR_SKIP_BACKGROUND_FILL);
  ApplyVRSetting(values, "DolphinXRRenderFixes", Config::GFX_VR_DOLPHINXR_RENDER_FIXES);
  ApplyVRSetting(values, "ScreenWhileZoomed", Config::GFX_VR_SCREEN_WHILE_ZOOMED);
  const bool has_d3d_thermal_palette_fix =
      values.find("MetroidD3DThermalPaletteFix") != values.end();
  ApplyVRSetting(values, "MetroidThermalVisorFix", Config::GFX_VR_METROID_THERMAL_VISOR_FIX);
  ApplyVRSetting(values, "MetroidD3DThermalPaletteFix",
                 Config::GFX_VR_METROID_D3D_THERMAL_PALETTE_FIX);
  if (!has_d3d_thermal_palette_fix)
  {
    const auto thermal_fix = values.find("MetroidThermalVisorFix");
    bool enabled = false;
    if (thermal_fix != values.end() && TryParse(thermal_fix->second, &enabled))
    {
      Config::SetCurrent(Config::GFX_VR_METROID_D3D_THERMAL_PALETTE_FIX, enabled);
      s_applied_vr_settings.insert("MetroidD3DThermalPaletteFix");
    }
  }
  ApplyVRSetting(values, "ClearEFBCopies", Config::GFX_VR_CLEAR_EFB_COPIES);
  ApplyVRSetting(values, "Gamma", Config::GFX_VR_GAMMA);
  ApplyVRSetting(values, "UseVulkanMultiview", Config::GFX_VR_USE_VULKAN_MULTIVIEW);
  ApplyVRSetting(values, "AndroidDirectToHMD", Config::GFX_VR_ANDROID_DIRECT_TO_HMD);
  ApplyVRSetting(values, "ResolutionScale", Config::GFX_VR_RESOLUTION_SCALE);
  ApplyVRSetting(values, "FoveationLevel", Config::GFX_VR_FOVEATION_LEVEL);
  ApplyVRSetting(values, "DynamicFoveation", Config::GFX_VR_FOVEATION_DYNAMIC);
  ApplyVRSetting(values, "FoveateEFB", Config::GFX_VR_EFB_FOVEATION);
  ApplyVRSetting(values, "SmartFoveateEFB", Config::GFX_VR_SMART_EFB_FOVEATION);
  ApplyVRSetting(values, "EyeTrackedFoveation", Config::GFX_VR_EYE_TRACKED_FOVEATION);
  // A game's file from before Foveated Rendering was one row: its Eye-Tracked Foveation on, with
  // the level Off, is Medium (FoveationLevelOf).
  if (const auto it = values.find("EyeTrackedFoveation"); it != values.end())
  {
    bool eye_tracked = false;
    const int level = Config::Get(Config::GFX_VR_FOVEATION_LEVEL);
    if (TryParse(it->second, &eye_tracked) &&
        Config::FoveationLevelOf(level, eye_tracked) != level)
    {
      Config::SetCurrent(Config::GFX_VR_FOVEATION_LEVEL,
                         Config::FoveationLevelOf(level, eye_tracked));
      s_applied_vr_settings.insert("FoveationLevel");
    }
  }
  ApplyVRSetting(values, "FoveationInnerRing", Config::GFX_VR_FOVEATION_INNER_RING);
  ApplyVRSetting(values, "FoveationMiddleRing", Config::GFX_VR_FOVEATION_MIDDLE_RING);
  ApplyVRSetting(values, "FoveationMiddleRate", Config::GFX_VR_FOVEATION_MIDDLE_RATE);
  ApplyVRSetting(values, "FoveationOuterRate", Config::GFX_VR_FOVEATION_OUTER_RATE);
  const bool has_passthrough = values.find("Passthrough") != values.end();
  ApplyVRSetting(values, "Passthrough", Config::GFX_VR_PASSTHROUGH);
  ApplyVRSetting(values, "Background", Config::GFX_VR_BACKGROUND);
  ApplyVRSetting(values, "ChromaKeyColor", Config::GFX_VR_CHROMA_KEY_COLOR);
  ApplyVRSetting(values, "SuperResolution", Config::GFX_VR_SUPER_RESOLUTION);
  ApplyVRSetting(values, "SuperResolutionSharpness", Config::GFX_VR_SUPER_RESOLUTION_SHARPNESS);
  ApplyVRSetting(values, "FrameGeneration", Config::GFX_VR_FRAME_GEN);
  ApplyVRSetting(values, "FrameGenerationFlowScale", Config::GFX_VR_FRAME_GEN_FLOW);
  // Legacy key from before the XR_FB_passthrough rework.
  if (!has_passthrough)
    ApplyVRSetting(values, "ARMode", Config::GFX_VR_PASSTHROUGH);
  ApplyVRSetting(values, "PassthroughRemoveBlackBackground",
                 Config::GFX_VR_PASSTHROUGH_REMOVE_BLACK_BG);
  ApplyVRSetting(values, "PassthroughRemoveBlackEFBClears",
                 Config::GFX_VR_PASSTHROUGH_REMOVE_BLACK_CLEARS);
  ApplyVRSetting(values, "PassthroughSceneOpacity", Config::GFX_VR_PASSTHROUGH_SCENE_OPACITY);
  ApplyVRSetting(values, "PassthroughCoverageMode", Config::GFX_VR_PASSTHROUGH_COVERAGE_MODE);
}
}  // namespace

SConfig* SConfig::m_Instance;

SConfig::SConfig()
{
  LoadDefaults();
  // Make sure we have log manager
  LoadSettings();
}

void SConfig::Init()
{
  m_Instance = new SConfig;
}

void SConfig::Shutdown()
{
  delete m_Instance;
  m_Instance = nullptr;
}

SConfig::~SConfig()
{
  SaveSettings();
}

void SConfig::SaveSettings()
{
  NOTICE_LOG_FMT(BOOT, "Saving settings to {}", File::GetUserPath(F_DOLPHINCONFIG_IDX));
  Config::Save();
}

void SConfig::LoadSettings()
{
  INFO_LOG_FMT(BOOT, "Loading Settings from {}", File::GetUserPath(F_DOLPHINCONFIG_IDX));
  Config::Load();

  const int forced_vbi_frequency = Config::Get(Config::GFX_VR_FORCED_VBI_FREQUENCY);
  const int normalized_forced_vbi_frequency =
      Config::NormalizeVRForcedVBIFrequency(forced_vbi_frequency);
  if (normalized_forced_vbi_frequency != forced_vbi_frequency)
  {
    Config::SetBase(Config::GFX_VR_FORCED_VBI_FREQUENCY, normalized_forced_vbi_frequency);
  }

  // Migrate the legacy boolean VR VBI override to the new explicit frequency setting.
  if (Config::Get(Config::GFX_VR_FORCED_VBI_FREQUENCY) == Config::GFX_VR_FORCED_VBI_FREQUENCY_OFF &&
      Config::Get(Config::GFX_VR_AUTO_VBI_FROM_HMD))
  {
    Config::SetBase(Config::GFX_VR_FORCED_VBI_FREQUENCY, Config::GFX_VR_FORCED_VBI_FREQUENCY_90);
    Config::SetBase(Config::GFX_VR_AUTO_VBI_FROM_HMD, false);
  }

  // Foveated Rendering is one row (as Azahar VR's): the old Eye-Tracked Foveation switch on, with
  // the level Off, becomes Medium, so nobody loses foveation. The switch is no longer read.
  // (Get, as above: there is no base layer in some unit tests.)
  if (Config::Get(Config::GFX_VR_EYE_TRACKED_FOVEATION))
  {
    Config::SetBase(Config::GFX_VR_FOVEATION_LEVEL,
                    Config::FoveationLevelOf(Config::Get(Config::GFX_VR_FOVEATION_LEVEL), true));
    Config::SetBase(Config::GFX_VR_EYE_TRACKED_FOVEATION, false);
  }

#ifdef ENABLE_VR
  // Low and High once left the rings at Medium's, which are the settings' defaults: they get their
  // own (as Azahar VR does for Low).
  const int level = Config::Get(Config::GFX_VR_FOVEATION_LEVEL);
  const VR::Foveation::Rings rings = VR::Foveation::ClampRings(
      Config::Get(Config::GFX_VR_FOVEATION_INNER_RING),
      Config::Get(Config::GFX_VR_FOVEATION_MIDDLE_RING),
      Config::Get(Config::GFX_VR_FOVEATION_MIDDLE_RATE),
      Config::Get(Config::GFX_VR_FOVEATION_OUTER_RATE));
  const auto preset = VR::Foveation::PresetRings(level);
  if (preset && *preset != rings && rings == VR::Foveation::PresetRings(2))
  {
    Config::SetBase(Config::GFX_VR_FOVEATION_INNER_RING, static_cast<int>(preset->inner_pct));
    Config::SetBase(Config::GFX_VR_FOVEATION_MIDDLE_RING, static_cast<int>(preset->middle_pct));
    Config::SetBase(Config::GFX_VR_FOVEATION_MIDDLE_RATE, static_cast<int>(preset->middle_rate));
    Config::SetBase(Config::GFX_VR_FOVEATION_OUTER_RATE, static_cast<int>(preset->outer_rate));
  }
#endif
}

void SConfig::ResetAllSettings()
{
  Config::ConfigChangeCallbackGuard config_guard;

  File::Delete(File::GetUserPath(F_DOLPHINCONFIG_IDX));
  File::Delete(File::GetUserPath(F_GFXCONFIG_IDX));
  File::Delete(File::GetUserPath(F_LOGGERCONFIG_IDX));
  File::Delete(File::GetUserPath(F_DUALSHOCKUDPCLIENTCONFIG_IDX));
  File::Delete(File::GetUserPath(F_FREELOOKCONFIG_IDX));
  File::Delete(File::GetUserPath(F_RETROACHIEVEMENTSCONFIG_IDX));
  File::Delete(File::GetUserPath(F_WIISYSCONF_IDX));

  for (Config::LayerType layer_type : Config::SEARCH_ORDER)
  {
    const std::shared_ptr<Config::Layer> layer = Config::GetLayer(layer_type);
    if (!layer)
      continue;
    layer->DeleteAllKeys();
  }

  Config::OnConfigChanged();
}

const std::string SConfig::GetGameID() const
{
  std::lock_guard<std::recursive_mutex> lock(m_metadata_lock);
  return m_game_id;
}

const std::string SConfig::GetGameTDBID() const
{
  std::lock_guard<std::recursive_mutex> lock(m_metadata_lock);
  return m_gametdb_id;
}

const std::string SConfig::GetGameIDElfDol() const
{
  std::lock_guard<std::recursive_mutex> lock(m_metadata_lock);
  return m_game_id_elf_dol;
}

const std::string SConfig::GetGameIDForTextures() const
{
  return GetGameIDsForTextures().front();
}

const std::vector<std::string> SConfig::GetGameIDsForTextures() const
{
  std::lock_guard<std::recursive_mutex> lock(m_metadata_lock);

  if (m_game_id_elf_dol.empty())
    return {m_game_id};

  return {fmt::format("{}-{}", m_game_id_elf_dol, m_game_id), m_game_id};
}

const std::string SConfig::GetTitleName() const
{
  std::lock_guard<std::recursive_mutex> lock(m_metadata_lock);
  return m_title_name;
}

const std::string SConfig::GetTitleDescription() const
{
  std::lock_guard<std::recursive_mutex> lock(m_metadata_lock);
  return m_title_description;
}

u64 SConfig::GetTitleID() const
{
  std::lock_guard<std::recursive_mutex> lock(m_metadata_lock);
  return m_title_id;
}

u16 SConfig::GetRevision() const
{
  std::lock_guard<std::recursive_mutex> lock(m_metadata_lock);
  return m_revision;
}

u32 SConfig::GetSimulatedMemorySize() const
{
  std::lock_guard<std::recursive_mutex> lock(m_metadata_lock);
  return m_simulated_memory_size;
}

void SConfig::ResetRunningGameMetadata()
{
  std::lock_guard<std::recursive_mutex> lock(m_metadata_lock);
  SetRunningGameMetadata("00000000", "", 0, 0, DiscIO::Region::Unknown, 0);
  SetElfDolID("");
}

void SConfig::SetRunningGameMetadata(const DiscIO::Volume& volume,
                                     const DiscIO::Partition& partition)
{
  std::lock_guard<std::recursive_mutex> lock(m_metadata_lock);

  if (partition == volume.GetGamePartition())
  {
    SetRunningGameMetadata(volume.GetGameID(), volume.GetGameTDBID(),
                           volume.GetTitleID().value_or(0), volume.GetRevision().value_or(0),
                           volume.GetRegion(), volume.GetSimulatedMemorySize());
  }
  else
  {
    SetRunningGameMetadata(volume.GetGameID(partition), volume.GetGameTDBID(partition),
                           volume.GetTitleID(partition).value_or(0),
                           volume.GetRevision(partition).value_or(0), volume.GetRegion(),
                           volume.GetSimulatedMemorySize());
  }
}

void SConfig::SetRunningGameMetadata(const IOS::ES::TMDReader& tmd, DiscIO::Platform platform)
{
  std::lock_guard<std::recursive_mutex> lock(m_metadata_lock);
  const u64 tmd_title_id = tmd.GetTitleId();

  // If we're launching a disc game, we want to read the revision from
  // the disc header instead of the TMD. They can differ.
  // (IOS HLE ES calls us with a TMDReader rather than a volume when launching
  // a disc game, because ES has no reason to be accessing the disc directly.)
  if (platform == DiscIO::Platform::WiiWAD ||
      !Core::System::GetInstance().GetDVDInterface().UpdateRunningGameMetadata(tmd_title_id))
  {
    // If not launching a disc game, just read everything from the TMD.
    SetRunningGameMetadata(tmd.GetGameID(), tmd.GetGameTDBID(), tmd_title_id, tmd.GetTitleVersion(),
                           tmd.GetRegion(), 0);
  }
}

void SConfig::SetRunningGameMetadata(const std::string& game_id)
{
  std::lock_guard<std::recursive_mutex> lock(m_metadata_lock);
  SetRunningGameMetadata(game_id, "", 0, 0, DiscIO::Region::Unknown, 0);
}

void SConfig::SetRunningGameMetadata(const DiscIO::N64Rom& rom, std::string_view file_name)
{
  std::lock_guard<std::recursive_mutex> lock(m_metadata_lock);
  const std::string game_id = DiscIO::GetN64GameID(rom, file_name);
  m_n64_mods_id = GameMods::GetN64ModsID(game_id, rom.crc1, rom.crc2);
  // No GameTDB ID: its N64 codes are the Wii's Virtual Console games.
  SetRunningGameMetadata(game_id, "", 0, rom.revision, rom.region, 0);
  m_title_name = DiscIO::GetN64Title(rom, file_name);
  m_title_description = fmt::format("{} ({})", m_title_name, game_id);
  Host_TitleChanged();
}

void SConfig::SetRunningGameMetadata(const WiiU::GameInfo& info)
{
  std::lock_guard<std::recursive_mutex> lock(m_metadata_lock);
  const std::string game_id = info.GetGameID();
  m_wiiu_title_id = info.title_id;
  // Not its title ID: that is looked up as one of the Wii's.
  SetRunningGameMetadata(game_id, info.GetGameTDBID(), 0, static_cast<u16>(info.version),
                         info.region, 0);
  m_title_name = info.name;
  m_title_description = fmt::format("{} ({})", m_title_name, game_id);
  Host_TitleChanged();
}

std::string SConfig::GetModsID() const
{
  std::lock_guard<std::recursive_mutex> lock(m_metadata_lock);
  const auto& system = Core::System::GetInstance();
  return system.IsWiiU() ? WiiU::GetModsID(m_wiiu_title_id) :
         system.IsN64()  ? m_n64_mods_id :
                           m_game_id;
}

void SConfig::SetRunningGameMetadata(const std::string& game_id, const std::string& gametdb_id,
                                     u64 title_id, u16 revision, DiscIO::Region region,
                                     u32 simulated_memory_size)
{
  std::lock_guard<std::recursive_mutex> lock(m_metadata_lock);
  const bool was_changed = m_game_id != game_id || m_gametdb_id != gametdb_id ||
                           m_title_id != title_id || m_revision != revision ||
                           m_simulated_memory_size != simulated_memory_size;
  m_game_id = game_id;
  m_gametdb_id = gametdb_id;
  m_title_id = title_id;
  m_revision = revision;
  m_simulated_memory_size = simulated_memory_size;

  if (game_id.length() == 6)
  {
    m_debugger_game_id = game_id;
  }
  else if (title_id != 0)
  {
    m_debugger_game_id =
        fmt::format("{:08X}_{:08X}", static_cast<u32>(title_id >> 32), static_cast<u32>(title_id));
  }
  else
  {
    m_debugger_game_id.clear();
  }

  if (!was_changed)
    return;

  if (game_id == "00000000")
  {
    m_title_name.clear();
    m_title_description.clear();
    return;
  }

  AchievementManager::GetInstance().CloseGame();

  const Core::TitleDatabase title_database;
  auto& system = Core::System::GetInstance();
  const DiscIO::Language language = GetLanguageAdjustedForRegion(system.IsWii(), region);
  m_title_name = title_database.GetTitleName(m_gametdb_id, language);
  m_title_description = title_database.Describe(m_gametdb_id, language);
  NOTICE_LOG_FMT(CORE, "Active title: {}", m_title_description);
  Host_TitleChanged();

  const bool is_running_or_starting = Core::IsRunningOrStarting(system);
  if (is_running_or_starting)
    Core::UpdateTitle(system);

  Config::AddLayer(ConfigLoaders::GenerateGlobalGameConfigLoader(game_id, revision));
  Config::AddLayer(ConfigLoaders::GenerateLocalGameConfigLoader(game_id, revision));
  ApplyGameVRConfigOverrides(game_id, revision == 0 ? std::nullopt : std::make_optional(revision));

  if (is_running_or_starting)
    DolphinAnalytics::Instance().ReportGameStart();
}

void SConfig::ReloadGameVRConfigOverrides()
{
  std::lock_guard<std::recursive_mutex> lock(m_metadata_lock);
  ApplyGameVRConfigOverrides(m_game_id,
                             m_revision == 0 ? std::nullopt : std::make_optional(m_revision));
}

static std::optional<u16> GetVRRevision(u16 revision)
{
  return revision == 0 ? std::nullopt : std::make_optional(revision);
}

bool SConfig::HasGameVRSetting(const std::string& key) const
{
  std::lock_guard<std::recursive_mutex> lock(m_metadata_lock);
  return s_applied_vr_settings.contains(key) ||
         (key == "Passthrough" && s_applied_vr_settings.contains("ARMode"));
}

bool SConfig::HasOwnGameVRSetting(const std::string& key) const
{
  std::lock_guard<std::recursive_mutex> lock(m_metadata_lock);
  return s_own_vr_settings.contains(key);
}

void SConfig::MarkGameVRSetting(const std::string& key)
{
  std::lock_guard<std::recursive_mutex> lock(m_metadata_lock);
  s_applied_vr_settings.insert(key);
}

void SConfig::SaveGameVRSetting(const std::string& key, const std::string& value)
{
  std::lock_guard<std::recursive_mutex> lock(m_metadata_lock);
  const std::string path = GetOwnVRINIPaths(m_game_id, GetVRRevision(m_revision)).front();
  std::string text;
  File::ReadFileToString(path, text);
  File::CreateFullPath(path);
  File::WriteStringToFile(path, GameSettingScope::EditVRSettings(text, key, value));
  s_own_vr_settings.insert(key);
}

std::optional<std::string> SConfig::RemoveGameVRSetting(const std::string& key)
{
  std::lock_guard<std::recursive_mutex> lock(m_metadata_lock);
  const std::optional<u16> revision = GetVRRevision(m_revision);
  for (const std::string& path : GetOwnVRINIPaths(m_game_id, revision))
  {
    std::string text;
    if (!File::ReadFileToString(path, text))
      continue;
    text = GameSettingScope::EditVRSettings(text, key, std::nullopt);
    if (text.empty())
      File::Delete(path);
    else
      File::WriteStringToFile(path, text);
  }
  s_own_vr_settings.erase(key);
  s_applied_vr_settings.erase(key);
  if (key == "Passthrough")
    s_applied_vr_settings.erase("ARMode");

  const VRSettingMap values = LoadVRSettingsFromINI(m_game_id, revision);
  auto it = values.find(key);
  if (it == values.end() && key == "Passthrough")
    it = values.find("ARMode");
  if (it == values.end())
    return std::nullopt;
  s_applied_vr_settings.insert(key);
  return it->second;
}

void SConfig::SetElfDolID(const std::string& game_id)
{
  std::lock_guard<std::recursive_mutex> lock(m_metadata_lock);
  m_game_id_elf_dol = game_id;
}

void SConfig::OnESTitleChanged()
{
  auto& system = Core::System::GetInstance();
  Pad::LoadConfig();
  Keyboard::LoadConfig();
  if (system.IsWii() && !Config::Get(Config::MAIN_BLUETOOTH_PASSTHROUGH_ENABLED))
  {
    Wiimote::LoadConfig();
  }

  ReloadTextures(system);
}

void SConfig::OnTitleDirectlyBooted(const Core::CPUThreadGuard& guard)
{
  auto& system = guard.GetSystem();
  if (!Core::IsRunningOrStarting(system))
    return;

  auto& ppc_symbol_db = system.GetPPCSymbolDB();

  if (ppc_symbol_db.LoadMapOnBoot(guard))
    Host_PPCSymbolsChanged();
  HLE::Reload(system);

  PatchEngine::Reload(system);
  WC24PatchEngine::Reload();

  // Note: Wii is handled by ES title change
  if (!system.IsWii())
  {
    ReloadTextures(system);
  }
}

void SConfig::ReloadTextures(Core::System& system)
{
  Pad::GenerateDynamicInputTextures();
  Keyboard::GenerateDynamicInputTextures();
  if (system.IsWii() && !Config::Get(Config::MAIN_BLUETOOTH_PASSTHROUGH_ENABLED))
  {
    Wiimote::GenerateDynamicInputTextures();
  }

  HiresTexture::Update();
}

void SConfig::LoadDefaults()
{
  bBootToPause = false;

  auto& system = Core::System::GetInstance();
  system.SetIsWii(false);
  system.SetIsTriforce(false);

  ResetRunningGameMetadata();
}

// Static method to make a simple game ID for elf/dol files
std::string SConfig::MakeGameID(std::string_view file_name)
{
  size_t lastdot = file_name.find_last_of(".");
  if (lastdot == std::string::npos)
    return "ID-" + std::string(file_name);
  return "ID-" + std::string(file_name.substr(0, lastdot));
}

struct SetGameMetadata
{
  SetGameMetadata(SConfig* config_, Core::System& system_, DiscIO::Region* region_)
      : config(config_), system(system_), region(region_)
  {
  }
  bool operator()(const BootParameters::Disc& disc) const
  {
    *region = disc.volume->GetRegion();
    system.SetIsWii(disc.volume->GetVolumeType() == DiscIO::Platform::WiiDisc);
    system.SetIsTriforce(disc.volume->GetVolumeType() == DiscIO::Platform::Triforce);
    config->m_disc_booted_from_game_list = true;
    config->SetRunningGameMetadata(*disc.volume, disc.volume->GetGamePartition());
    return true;
  }

  bool operator()(const BootParameters::Executable& executable) const
  {
    if (!executable.reader->IsValid())
      return false;

    *region = DiscIO::Region::Unknown;
    system.SetIsWii(executable.reader->IsWii());

    // Strip the .elf/.dol file extension and directories before the name
    SplitPath(executable.path, nullptr, &config->m_debugger_game_id, nullptr);

    // Set DOL/ELF game ID appropriately
    std::string executable_path = executable.path;
    constexpr char BACKSLASH = '\\';
    constexpr char FORWARDSLASH = '/';
    std::ranges::replace(executable_path, BACKSLASH, FORWARDSLASH);
    const std::string made_game_id = SConfig::MakeGameID(PathToFileName(executable_path));
    config->SetRunningGameMetadata(made_game_id);
    config->SetElfDolID(made_game_id);

    Host_TitleChanged();

    return true;
  }

  bool operator()(const DiscIO::VolumeWAD& wad) const
  {
    if (!wad.GetTMD().IsValid())
    {
      PanicAlertFmtT("This WAD is not valid.");
      return false;
    }
    if (!IOS::ES::IsChannel(wad.GetTMD().GetTitleId()))
    {
      PanicAlertFmtT("This WAD is not bootable.");
      return false;
    }

    const IOS::ES::TMDReader& tmd = wad.GetTMD();
    *region = tmd.GetRegion();
    system.SetIsWii(true);
    config->SetRunningGameMetadata(tmd, DiscIO::Platform::WiiWAD);

    return true;
  }

  bool operator()(const BootParameters::NANDTitle& nand_title) const
  {
    IOS::HLE::Kernel ios;
    const IOS::ES::TMDReader tmd = ios.GetESCore().FindInstalledTMD(nand_title.id);
    if (!tmd.IsValid() || !IOS::ES::IsChannel(nand_title.id))
    {
      PanicAlertFmtT("This title cannot be booted.");
      return false;
    }

    *region = tmd.GetRegion();
    system.SetIsWii(true);
    config->SetRunningGameMetadata(tmd, DiscIO::Platform::WiiWAD);

    return true;
  }

  bool operator()(const BootParameters::IPL& ipl) const
  {
    *region = ipl.region;
    system.SetIsWii(false);
    Host_TitleChanged();

    return true;
  }

  bool operator()(const BootParameters::DFF& dff) const
  {
    std::unique_ptr<FifoDataFile> dff_file(FifoDataFile::Load(dff.dff_path, true));
    if (!dff_file)
      return false;

    *region = DiscIO::Region::NTSC_U;
    system.SetIsWii(dff_file->GetIsWii());

    const std::string& game_id = dff_file->GetGameId();
    if (game_id == DEFAULT_GAME_ID)
    {
      Host_TitleChanged();
    }
    else
    {
      config->SetRunningGameMetadata(game_id);
    }

    return true;
  }

  bool operator()(const BootParameters::N64& n64) const
  {
    if (NetPlay::IsNetPlayRunning())
    {
      PanicAlertFmtT("N64 games cannot be played with NetPlay.");
      return false;
    }
    if (system.GetMovie().IsMovieActive())
    {
      PanicAlertFmtT("Input cannot be recorded or played back in N64 games.");
      return false;
    }

    *region = n64.rom.region;
    system.SetIsWii(false);
    system.SetIsTriforce(false);
    system.SetIsN64(true);
    config->SetRunningGameMetadata(n64.rom, PathToFileName(n64.path));

    // After the game's own settings, which may choose a backend.
    return CheckLibrary(N64::GetBootError());
  }

  bool operator()(const BootParameters::WiiU& wiiu) const
  {
    if (NetPlay::IsNetPlayRunning())
    {
      PanicAlertFmtT("Wii U games cannot be played with NetPlay.");
      return false;
    }
    if (system.GetMovie().IsMovieActive())
    {
      PanicAlertFmtT("Input cannot be recorded or played back in Wii U games.");
      return false;
    }

    *region = wiiu.info.region;
    system.SetIsWii(false);
    system.SetIsTriforce(false);
    system.SetIsWiiU(true);
    config->SetRunningGameMetadata(wiiu.info);
    return CheckLibrary(WiiU::GetBootError());
  }

private:
  // Undoes all of it when there is an error.
  bool CheckLibrary(const std::string& error) const
  {
    if (error.empty())
      return true;
    system.SetIsN64(false);
    system.SetIsWiiU(false);
    config->ResetRunningGameMetadata();
    Config::ClearCurrentRunLayer();
    Config::RemoveLayer(Config::LayerType::GlobalGame);
    Config::RemoveLayer(Config::LayerType::LocalGame);
    PanicAlertFmt("{}", error);
    return false;
  }

  SConfig* config;
  Core::System& system;
  DiscIO::Region* region;
};

bool SConfig::SetPathsAndGameMetadata(Core::System& system, const BootParameters& boot)
{
  system.SetIsMIOS(false);
  system.SetIsN64(false);
  system.SetIsWiiU(false);
  m_disc_booted_from_game_list = false;
  if (!std::visit(SetGameMetadata(this, system, &m_region), boot.parameters))
    return false;

  if (m_region == DiscIO::Region::Unknown)
    m_region = Config::Get(Config::MAIN_FALLBACK_REGION);

  if (system.IsTriforce())
    m_region = DiscIO::Region::DEV;

  // Set up paths
  const std::string region_dir = Config::GetDirectoryForRegion(Config::ToGameCubeRegion(m_region));
  m_strSRAM = File::GetUserPath(F_GCSRAM_IDX);
  m_strBootROM = Config::GetBootROMPath(region_dir);

  return true;
}

DiscIO::Language SConfig::GetCurrentLanguage(bool wii) const
{
  DiscIO::Language language;
  if (wii)
    language = static_cast<DiscIO::Language>(Config::Get(Config::SYSCONF_LANGUAGE));
  else
    language = DiscIO::FromGameCubeLanguage(Config::Get(Config::MAIN_GC_LANGUAGE));

  // Get rid of invalid values (probably doesn't matter, but might as well do it)
  if (language > DiscIO::Language::Unknown || language < DiscIO::Language::Japanese)
    language = DiscIO::Language::Unknown;
  return language;
}

DiscIO::Language SConfig::GetLanguageAdjustedForRegion(bool wii, DiscIO::Region region) const
{
  const DiscIO::Language language = GetCurrentLanguage(wii);

  if (!wii && region == DiscIO::Region::NTSC_K)
    region = DiscIO::Region::NTSC_J;  // NTSC-K only exists on Wii, so use a fallback

  if (!wii && region == DiscIO::Region::NTSC_J && language == DiscIO::Language::English)
    return DiscIO::Language::Japanese;  // English and Japanese both use the value 0 in GC SRAM

  if (!Config::Get(Config::MAIN_OVERRIDE_REGION_SETTINGS))
  {
    if (region == DiscIO::Region::NTSC_J)
      return DiscIO::Language::Japanese;

    if (region == DiscIO::Region::NTSC_U && language != DiscIO::Language::English &&
        (!wii || (language != DiscIO::Language::French && language != DiscIO::Language::Spanish)))
    {
      return DiscIO::Language::English;
    }

    if (region == DiscIO::Region::PAL &&
        (language < DiscIO::Language::English || language > DiscIO::Language::Dutch))
    {
      return DiscIO::Language::English;
    }

    if (region == DiscIO::Region::NTSC_K)
      return DiscIO::Language::Korean;
  }

  return language;
}

Common::IniFile SConfig::LoadDefaultGameIni() const
{
  return LoadDefaultGameIni(GetGameID(), m_revision);
}

Common::IniFile SConfig::LoadLocalGameIni() const
{
  return LoadLocalGameIni(GetGameID(), m_revision);
}

Common::IniFile SConfig::LoadGameIni() const
{
  return LoadGameIni(GetGameID(), m_revision);
}

Common::IniFile SConfig::LoadDefaultGameIni(std::string_view id, std::optional<u16> revision)
{
  Common::IniFile game_ini;
  for (const std::string& filename : ConfigLoaders::GetGameIniFilenames(id, revision))
    game_ini.Load(File::GetSysDirectory() + GAMESETTINGS_DIR DIR_SEP + filename, true);
  return game_ini;
}

Common::IniFile SConfig::LoadLocalGameIni(std::string_view id, std::optional<u16> revision)
{
  Common::IniFile game_ini;
  for (const std::string& filename : ConfigLoaders::GetGameIniFilenames(id, revision))
    game_ini.Load(File::GetUserPath(D_GAMESETTINGS_IDX) + filename, true);
  return game_ini;
}

Common::IniFile SConfig::LoadGameIni(std::string_view id, std::optional<u16> revision)
{
  Common::IniFile game_ini;
  for (const std::string& filename : ConfigLoaders::GetGameIniFilenames(id, revision))
    game_ini.Load(File::GetSysDirectory() + GAMESETTINGS_DIR DIR_SEP + filename, true);
  for (const std::string& filename : ConfigLoaders::GetGameIniFilenames(id, revision))
    game_ini.Load(File::GetUserPath(D_GAMESETTINGS_IDX) + filename, true);
  return game_ini;
}

std::string SConfig::GetGameTDBImageRegionCode(bool wii, DiscIO::Region region) const
{
  switch (region)
  {
  case DiscIO::Region::NTSC_J:
  {
    // Taiwanese games share the Japanese region code however their title ID ends with 'W'.
    // GameTDB differentiates the covers using the code "ZH".
    if (m_game_id.size() >= 4 && m_game_id.at(3) == 'W')
      return "ZH";

    return "JA";
  }
  case DiscIO::Region::NTSC_U:
    return "US";
  case DiscIO::Region::NTSC_K:
    return "KO";
  case DiscIO::Region::PAL:
  {
    const auto user_lang = GetCurrentLanguage(wii);
    switch (user_lang)
    {
    case DiscIO::Language::German:
      return "DE";
    case DiscIO::Language::French:
      return "FR";
    case DiscIO::Language::Spanish:
      return "ES";
    case DiscIO::Language::Italian:
      return "IT";
    case DiscIO::Language::Dutch:
      return "NL";
    case DiscIO::Language::English:
    default:
      return "EN";
    }
  }
  default:
    return "EN";
  }
}
