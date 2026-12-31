// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <bitset>
#include <cstddef>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "Common/CommonTypes.h"

#include "Core/GameSettingScope.h"

namespace Config
{
struct Location;
}
enum class AspectMode : int;

// The settings in the VR menu as data: what rows there are, where they are, what they say and the
// config behind them. What a setting is called here is what it is called on the settings page
// (VRPane). No OpenXR here (unit tested).
namespace VR::UI
{
enum class SettingId : int
{
  None = -1,

  // Screen
  Distance,
  Size,
  ScreenCurve,
  AspectRatio,
  LockScreen,
  ScreenLayout,
  ScreenGap,
  WristScreenSize,
  WristScreenOpacity,
  WristScreenAngle,
  WristScreenArm,
  SecondaryScreenSize,
  DetachScreens,
  SwapScreens,
  HideSecondaryScreen,
  GazeDimSecondary,
  GazeDimAmount,
  VirtualScreen,

  // General
  Background,
  KeyColor,
  Controllers,
  MotionControls,
  TouchpadTouch,
  TouchpadSide,
  TouchpadTouchLeft,
  PointerDot,
  TouchpadRecentre,
  MouseMode,
  CursorSpeed,
  MouseRecentre,
  WindowScale,
  FastForwardSpeed,
  MenuPausesGame,
  PointerBeams,
  Messages,
  FramePacing,
  RefreshRate,
  Autosave,
  AutosaveEvery,
  AutosaveKeep,
  DownloadGameCovers,
  FastForwardAudio,
  MenuSounds,
  CheckForUpdates,
  L3SwitchesDisplay,
  ShareButtons,

  // Graphics
  ScreenDepth,
  Conversion3D,
  Convergence,
  LayerSeparation,
  ScreenHudDepth,
  WindowParallax,
  MotionClarity,
  FrameGen,
  FrameGenFlow,
  InternalResolution,
  DynamicResolution,
  SuperResolution,
  SuperResolutionSharpness,
  TextureFiltering,
  AnisotropicFiltering,
  AntiAliasing,
  ShaderCompilation,
  WidescreenHack,
  SkipEFBAccess,
  EFBCopiesToTexture,
  XFBCopiesToTexture,
  FoveatedRendering,
  FoveateEFB,
  SmartFoveatedEFB,
  FoveationInnerRing,
  FoveationMiddleRing,
  FoveationMiddleRate,
  FoveationOuterRate,
  Gamma,
  Shader,
  NonBlockingEFBCopies,
  NonBlockingPerfQueries,
  SkipOverwrittenClears,
  SplitGpuWork,
  VulkanRecordingWorker,
  PinEmulationThreads,
  PerformanceHint,
  PerformanceLog,

  // Immersive
  ImmersiveMode,  // GFX_VR_PRESENTATION_MODE: On is Immersive, Off Stereoscopic 3D
  WorldScale,
  Strength3D,
  LeanBackOn,
  LeanBack,
  CameraForwardOn,
  CameraForward,
  CameraHeightOn,
  CameraHeight,
  CameraAnchor,
  HeadTracking,
  HudLayerSeparation,
  RemoveBars,
  ScreenWhileZoomed,
  DolphinXRRenderFixes,
  HeadCPUCull,
  WiimoteMotionModel,
  WiimoteMotionPitch,
  PerEyeScreenCopies,
  SkipBackgroundFill,

  // Online
  Achievements,
  AchievementsHardcore,
  AchievementPopUps,
  AchievementPopUpPosition,
  AchievementProgress,
  AchievementChallenges,
  LeaderboardTimer,

  // Stats
  ShowStats,
  StatsPosition,

  Count,
};

constexpr std::size_t NUM_SETTINGS = static_cast<std::size_t>(SettingId::Count);

// Where the rows are: the Position tab, a section of the Settings tab, the Stats tab, or Edit
// Controls.
enum class MenuSection
{
  Screen,
  General,
  Graphics,
  Immersive,
  Online,
  Stats,
  EditControls,  // on its page, not in a list
  Count,
};

constexpr std::size_t NUM_SECTIONS = static_cast<std::size_t>(MenuSection::Count);

enum class RowKind
{
  Header,
  Switch,
  Segmented,
  Dropdown,
  Slider,
};

enum class SettingScope
{
  Global,
  PerGame,
};

using SettingStore = GameSettingScope::Store;

enum class Applies
{
  Now,
  NextGame,
  NextStart,  // of Boto VR
};

enum class RowDisplay
{
  Any,
  Screen,  // Stereoscopic 3D: Immersive Mode off
  Immersive,
};

struct SettingOption
{
  std::string label;
  float value = 0.0f;
  // This choice's own tooltip, when the choices need explaining; empty: the row's.
  std::string tooltip;
};

struct SettingRow
{
  SettingId id = SettingId::None;
  MenuSection section = MenuSection::General;
  RowKind kind = RowKind::Switch;
  std::string label;
  std::string tooltip;
  SettingStore store = SettingStore::Global;
  Applies applies = Applies::Now;
  RowDisplay display = RowDisplay::Any;
  // Segmented, Dropdown, and a Slider that stops only at these.
  std::vector<SettingOption> options;
  // Slider.
  float minimum = 0.0f;
  float maximum = 1.0f;
  float step = 1.0f;
  bool exponential = false;
  std::string (*format)(float) = nullptr;
  // Slider: the switch that turns it on, at the end of its row and not in a row of its own.
  SettingId turned_on_by = SettingId::None;
  bool in_next_row = false;
};

// Every setting as a number: a switch is 0 or 1, a choice is its option's value.
using SettingNumbers = std::array<float, NUM_SETTINGS>;

struct SettingValues
{
  SettingNumbers global{};
  SettingNumbers game{};  // what the running game has
  // The settings that the game has a value of its own for, so that the global one is not used, and
  // those of them where that is the player's.
  std::bitset<NUM_SETTINGS> game_value;
  std::bitset<NUM_SETTINGS> own_value;
  // Anti-aliasing the GPU can do.
  std::vector<u32> aa_modes;
  // The post-processing shaders the Shader row offers (PickShaders): option i + 1 is shaders[i],
  // 0 is Off.
  std::vector<std::string> shaders;

  bool operator==(const SettingValues&) const = default;
};

struct SettingState
{
  SettingValues values;
  SettingScope scope = SettingScope::PerGame;
  bool has_game = false;
  bool immersive = false;
  bool can_switch_mode = true;
  bool l3_switches_display = true;  // GFX_VR_L3_SWITCHES_DISPLAY, for the controls help
  bool can_curve = true;  // the VR runtime
  bool can_passthrough = true;  // OpenXRManager::SupportsPassthrough
  bool can_frame_gen = true;    // not on standalone headsets
  bool can_pin_threads = true;  // not on Windows
  bool has_window_scale = true;  // the window has it in Steam's Game Mode only
  bool can_eye_track = false;  // OpenXRManager::CanOfferEyeTrackedFoveation
  bool has_eye_gaze = false;   // OpenXRManager::HasEyeGaze
  bool has_two_touchpads = false;  // WiiUPads::HasTwoTouchpads
  bool has_mouse = false;          // one the headset reads (mouse_feed.h)
  bool can_foveate = true;  // OpenXRManager::CanOfferFoveation, or for a Wii U game the shading rate image
  bool n64 = false;  // the running game, which RT64 draws
  bool wiiu = false;  // the running game, which Cemu draws

  // The running game's, or the global one, as chosen.
  float Get(SettingId id) const;
  bool IsOn(SettingId id) const { return Get(id) != 0.0f; }
  // What is shown until the config has it.
  void Set(SettingId id, float value);

  bool operator==(const SettingState&) const = default;
};

// Why a row cannot be changed.
enum class Lock
{
  None,
  GameValue,
  ScreenOnly,
  ImmersiveOnly,
  DisplayFixed,
  AutosaveOff,
  SwitchedOff,
  CannotCurve,
  NoChromaKey,
  SuperResolutionOff,
  FrameGenOff,
  BlackFrameInsertionOn,
  AchievementsOff,
  PopUpsOff,
  DepthOff,  // 3D Depth is Off: plain 2D
  ConversionOff,  // a Wii U game with 3D Conversion Off
  CannotFoveate,
};

const std::vector<SettingRow>& GetSettingRows();
// Rows of things this headset and GPU cannot do (the eye-tracked rings), or that do nothing in the
// running game, are not shown.
bool IsRowShown(const SettingRow& row, const SettingState& state);
const SettingRow& GetSettingRow(SettingId id);

// How many settings of a section the player gave a value for the running game only.
int CountOwnValues(MenuSection section, const SettingState& state);
std::string DescribeOwnValues(int count);

Lock GetLock(const SettingRow& row, const SettingState& state);
std::string ExplainLock(Lock lock, const SettingRow& row);

// The screen's curve with the grip and the D-Pad: one step more or less.
float StepScreenCurve(float degrees, int steps);

// The options there are to choose from.
std::vector<SettingOption> GetOptions(const SettingRow& row, const SettingState& state);

// The shaders the Shader row offers, as many as its menu holds: the player's own (`own`, from the
// Shaders folder of the user folder) first, then the few of Dolphin's (`bundled`) that suit a
// headset, and the ones in use (`in_use`, empty for none) always.
constexpr std::size_t MAX_SHADERS = 9;
// A shader's name in the menu, from its file name (no extension): Sys's own have theirs, the
// player's have spaces for underscores and capitals at the start of the words.
std::string ShaderLabel(std::string_view file);
std::vector<std::string> PickShaders(std::vector<std::string> own,
                                     const std::vector<std::string>& bundled,
                                     const std::vector<std::string>& in_use);
// The option for a value, or -1.
int FindOption(const std::vector<SettingOption>& options, float value);

// 0..1 along a slider, and back (at the slider's steps).
float SliderFraction(const SettingRow& row, float value);
float SliderValue(const SettingRow& row, float t);
std::string FormatValue(const SettingRow& row, float value);
// The same, with the options that depend on the state (GetOptions).
std::string FormatValue(const SettingRow& row, float value, const SettingState& state);

// Aspect Ratio's value for Dolphin's aspect mode and custom width and height, and the custom shape
// (width, height) a value stands for.
float AspectRatioValue(AspectMode mode, int width, int height);
std::optional<std::pair<int, int>> AspectRatioShape(float value);

// The config key of a row: the one its control on the Qt settings pages has
// (Tools/check-vr-menu.py compares the two).
const Config::Location& GetSettingLocation(SettingId id);

// The config. Host thread.
SettingValues ReadSettings();
// Without `save` (a slider that is being moved), a game's value is for now only.
void WriteSetting(SettingId id, float value, SettingScope scope, bool save);
// The player's values for this game go.
void UseGlobalValues(MenuSection section);
}  // namespace VR::UI
