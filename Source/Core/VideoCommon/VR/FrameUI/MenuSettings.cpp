// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "VideoCommon/VR/FrameUI/MenuSettings.h"

#include "VideoCommon/VR/eye_foveation.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <iterator>
#include <optional>
#include <type_traits>
#include <utility>

#include <fmt/format.h>

#include "Common/CommonPaths.h"
#include "Common/Config/Config.h"
#include "Common/Contains.h"
#include "Common/FileSearch.h"
#include "Common/FileUtil.h"
#include "Common/StringUtil.h"

#include "Core/AchievementManager.h"
#include "Core/Config/AchievementSettings.h"
#include "Core/Config/GraphicsSettings.h"
#include "Core/Config/MainSettings.h"
#include "Core/Config/UISettings.h"
#include "Core/SelfUpdate/SelfUpdate.h"

#include "UICommon/GameCovers.h"

#include "VideoCommon/PostProcessing.h"
#include "VideoCommon/VideoConfig.h"

namespace VR::UI
{
namespace
{
std::size_t Index(SettingId id)
{
  return static_cast<std::size_t>(id);
}

template <typename T>
float ToNumber(T value)
{
  return static_cast<float>(value);
}

template <typename T>
T FromNumber(float number)
{
  if constexpr (std::is_same_v<T, bool>)
    return number != 0.0f;
  else if constexpr (std::is_same_v<T, float>)
    return number;
  else
    return static_cast<T>(std::lround(number));
}

// ---- Values in words ----

std::string FormatMeters(float value)
{
  return fmt::format("{:.1f} m", value);
}

std::string FormatNumber(float value)
{
  return fmt::format("{:.0f}", value);
}

std::string FormatMinutes(float value)
{
  return fmt::format("{:.0f} min", value);
}

std::string FormatPercent(float value)
{
  return fmt::format("{:.0f}%", value);
}

std::string FormatDegrees(float value)
{
  return fmt::format("{:.1f}\u00b0", value);
}

std::string FormatWholeDegrees(float value)
{
  return fmt::format("{:.0f}\u00b0", value);
}

std::string FormatCentimetres(float value)
{
  return fmt::format("{:.0f} cm", value);
}

std::string FormatWorldScale(float value)
{
  return fmt::format("{:.4g}", value);
}

std::string FormatCurve(float value)
{
  return value < 0.5f ? "Off" : fmt::format("{:.0f}\u00b0", value);
}

std::string FormatHudDepth(float value)
{
  return value <= 0.001f ? "Off" : fmt::format("{:.2f} m", value);
}

std::string FormatHudShift(float value)
{
  if (std::abs(value) < 0.5f)
    return "Off";
  return fmt::format("{:+.0f}", value);
}

std::string FormatGamma(float value)
{
  return value <= 1.01f ? "Off" : fmt::format("{:.1f}", value);
}

std::string FormatDepth(float value)
{
  if (Config::IsVRScreenDepthOff(value))
    return "Off";
  return value > 99.5f ? "Natural" : fmt::format("{:.0f}%", value);
}

// ---- The rows ----

SettingRow MakeRow(SettingId id, MenuSection section, RowKind kind, std::string label,
                   std::string tooltip)
{
  SettingRow row;
  row.id = id;
  row.section = section;
  row.kind = kind;
  row.label = std::move(label);
  row.tooltip = std::move(tooltip);
  return row;
}

// As on the settings page: on Linux, Immersive's picture is always opaque.
#ifdef _WIN32
constexpr RowDisplay PASSTHROUGH_DISPLAY = RowDisplay::Any;
#else
constexpr RowDisplay PASSTHROUGH_DISPLAY = RowDisplay::Screen;
#endif

// Under the Saves header, as Azahar for Frame's.
constexpr const char* AUTOSAVE_EVERY = "Every";
constexpr const char* AUTOSAVE_KEEP = "Keep";

SettingRow MakeHeader(MenuSection section, std::string label)
{
  return MakeRow(SettingId::None, section, RowKind::Header, std::move(label), {});
}

struct Range
{
  float minimum = 0.0f;
  float maximum = 1.0f;
  float step = 1.0f;
};

SettingRow MakeSlider(SettingId id, MenuSection section, std::string label, std::string tooltip,
                      Range range, std::string (*format)(float))
{
  SettingRow row = MakeRow(id, section, RowKind::Slider, std::move(label), std::move(tooltip));
  row.minimum = range.minimum;
  row.maximum = range.maximum;
  row.step = range.step;
  row.format = format;
  return row;
}

SettingRow MakeChoice(SettingId id, MenuSection section, RowKind kind, std::string label,
                      std::string tooltip, std::vector<SettingOption> options)
{
  SettingRow row = MakeRow(id, section, kind, std::move(label), std::move(tooltip));
  row.options = std::move(options);
  return row;
}

SettingRow With(SettingRow row, SettingStore store, RowDisplay display = RowDisplay::Any,
                Applies applies = Applies::Now)
{
  row.store = store;
  row.display = display;
  row.applies = applies;
  return row;
}

constexpr std::array SCREEN_CURVES{0, 15, 30, 45, 60, 75, 90};

// Aspect Ratio: Dolphin's Automatic, Standard (4:3) and Widescreen (16:9), then shapes for games and codes that draw wider or
// narrower (Custom (Stretch) with this width and height).
struct ScreenShape
{
  int width;
  int height;
};
constexpr std::array<ScreenShape, 3> SCREEN_SHAPES{{{21, 9}, {16, 10}, {3, 2}}};
// The row's value of SCREEN_SHAPES[0]; the others follow it.
constexpr float FIRST_SHAPE = 10.0f;

std::vector<SettingOption> AspectRatioOptions()
{
  std::vector<SettingOption> options{{"Automatic", ToNumber(AspectMode::Auto)},
                                     {"Standard (4:3)", ToNumber(AspectMode::ForceStandard)},
                                     {"Widescreen (16:9)", ToNumber(AspectMode::ForceWide)}};
  for (std::size_t i = 0; i < SCREEN_SHAPES.size(); ++i)
  {
    const ScreenShape& shape = SCREEN_SHAPES[i];
    options.push_back({shape.width == 21 && shape.height == 9 ?
                           std::string("Ultrawide (21:9)") :
                           fmt::format("{}:{}", shape.width, shape.height),
                       FIRST_SHAPE + ToNumber(i)});
  }
  return options;
}

std::vector<SettingRow> MakeScreenRows()
{
  using enum SettingId;
  constexpr MenuSection SECTION = MenuSection::Screen;
  SettingRow curve = MakeSlider(ScreenCurve, SECTION, "Screen Curve",
                                "Bends the screen so its sides come toward you.", {}, FormatCurve);
  for (const int degrees : SCREEN_CURVES)
    curve.options.push_back({fmt::format("{}", degrees), ToNumber(degrees)});
  // No Display row: Immersive Mode, at the top of the Immersive section, is the display (as Azahar
  // VR's).
  return {
      With(MakeSlider(Distance, SECTION, "Distance",
                      "How far away the screen is, or in Immersive the 2D parts' screen.",
                      {Config::GFX_VR_SCREEN_DISTANCE_MIN, Config::GFX_VR_SCREEN_DISTANCE_MAX,
                       Config::GFX_VR_SCREEN_DISTANCE_STEP},
                      FormatMeters),
           SettingStore::VRFile),
      With(MakeSlider(Size, SECTION, "Size",
                      "How tall the screen is, or in Immersive the 2D parts' screen.",
                      {Config::GFX_VR_SCREEN_SIZE_MIN, Config::GFX_VR_SCREEN_SIZE_MAX,
                       Config::GFX_VR_SCREEN_SIZE_STEP},
                      FormatMeters),
           SettingStore::VRFile),
      With(std::move(curve), SettingStore::VRFile, RowDisplay::Screen),
      With(MakeChoice(AspectRatio, SECTION, RowKind::Dropdown, "Aspect Ratio",
                      "The screen's aspect ratio, for games or mods that change it.",
                      AspectRatioOptions()),
           SettingStore::LocalGame, RowDisplay::Screen),
      With(MakeRow(LockScreen, SECTION, RowKind::Switch, "Lock Screen",
                   "Keeps the grips from moving the screen."),
           SettingStore::Global, RowDisplay::Screen),
      // Azahar VR's, for its second screen.
      With(MakeChoice(ScreenLayout, SECTION, RowKind::Segmented, "Screen Layout",
                      "Where the Secondary Screen sits.",
                      {{"Stacked", 0.0f, "Below the Primary Screen."},
                       {"Side by Side", 1.0f, "To the right of the Primary Screen."},
                       {"Wrist", 2.0f, "On the wrist of the hand you don't aim with."}}),
           SettingStore::VRFile, RowDisplay::Screen),
      // Wrist's own, in the others' place.
      With(MakeSlider(WristScreenSize, SECTION, "Secondary Screen Size",
                      "How big it is on your wrist.",
                      {ToNumber(Config::GFX_VR_WRIST_SCREEN_SIZE_MIN),
                       ToNumber(Config::GFX_VR_WRIST_SCREEN_SIZE_MAX), 10.0f},
                      FormatPercent),
           SettingStore::VRFile, RowDisplay::Screen),
      With(MakeSlider(WristScreenOpacity, SECTION, "Secondary Screen Opacity",
                      "Lower lets you see through it.",
                      {ToNumber(Config::GFX_VR_WRIST_SCREEN_OPACITY_MIN), 100.0f, 10.0f},
                      FormatPercent),
           SettingStore::VRFile, RowDisplay::Screen),
      With(MakeSlider(WristScreenAngle, SECTION, "Wrist Angle",
                      "0\u00b0 is the back of your wrist, 180\u00b0 the inside.",
                      {0.0f, ToNumber(Config::GFX_VR_WRIST_SCREEN_ANGLE_MAX), 5.0f},
                      FormatWholeDegrees),
           SettingStore::VRFile, RowDisplay::Screen),
      With(MakeSlider(WristScreenArm, SECTION, "Arm Position", "Higher moves it toward your hand.",
                      {-ToNumber(Config::GFX_VR_WRIST_SCREEN_ARM_MAX),
                       ToNumber(Config::GFX_VR_WRIST_SCREEN_ARM_MAX), 1.0f},
                      FormatCentimetres),
           SettingStore::VRFile, RowDisplay::Screen),
      With(MakeSlider(ScreenGap, SECTION, "Screen Gap", "How far apart the two screens are.",
                      {0.0f, ToNumber(Config::GFX_VR_SCREEN_GAP_MAX), 1.0f}, FormatWholeDegrees),
           SettingStore::VRFile, RowDisplay::Screen),
      With(MakeSlider(SecondaryScreenSize, SECTION, "Secondary Screen Size",
                      "How large the Secondary Screen is.",
                      {ToNumber(Config::GFX_VR_SECONDARY_SCREEN_SIZE_MIN),
                       ToNumber(Config::GFX_VR_SECONDARY_SCREEN_SIZE_MAX), 5.0f},
                      FormatPercent),
           SettingStore::VRFile, RowDisplay::Screen),
      With(MakeRow(DetachScreens, SECTION, RowKind::Switch, "Detach Screens",
                   "The Secondary Screen moves on its own."),
           SettingStore::VRFile, RowDisplay::Screen),
      With(MakeRow(SwapScreens, SECTION, RowKind::Switch, "Swap Screens",
                   "The two screens trade pictures."),
           SettingStore::VRFile, RowDisplay::Screen),
      With(MakeRow(HideSecondaryScreen, SECTION, RowKind::Switch, "Hide Secondary Screen",
                   "Shows only the Primary Screen."),
           SettingStore::VRFile, RowDisplay::Screen),
      // With eye tracking.
      With(MakeRow(GazeDimSecondary, SECTION, RowKind::Switch, "Gaze-Dim Secondary Screen",
                   "Dims the Secondary Screen until you look at it."),
           SettingStore::VRFile, RowDisplay::Screen),
      With(MakeSlider(GazeDimAmount, SECTION, "Dim Amount",
                      "How much the Secondary Screen dims while you're not looking at it.",
                      {0.0f, 100.0f, 10.0f}, FormatPercent),
           SettingStore::VRFile, RowDisplay::Screen),
      With(MakeRow(VirtualScreen, SECTION, RowKind::Switch, "2D Parts on a Screen",
                   "Puts menus, videos and the HUD on a screen in front of you."),
           SettingStore::VRFile, RowDisplay::Immersive),
  };
}

std::vector<SettingRow> MakeGeneralRows()
{
  using enum SettingId;
  constexpr MenuSection SECTION = MenuSection::General;
  SettingRow every = MakeSlider(AutosaveEvery, SECTION, AUTOSAVE_EVERY,
                                "Minutes of play between autosaves.", {}, FormatMinutes);
  for (const int minutes : {1, 2, 5, 10, 15})
    every.options.push_back({fmt::format("{}", minutes), ToNumber(minutes)});
  std::vector<SettingRow> rows{
      // Passthrough and Chroma Key, as Azahar VR's Background.
      With(MakeChoice(Background, SECTION, RowKind::Segmented, "Background",
                      "What shows behind the screen.",
                      {{"Black", 0.0f, "A black space around the screen."},
                       {"Passthrough", 1.0f, "The headset's cameras show your room around the screen."},
                       {"Chroma Key", 2.0f,
                        "One flat colour around the screen, for Virtual Desktop or OBS to remove."}}),
           SettingStore::VRFile, PASSTHROUGH_DISPLAY),
      With(MakeChoice(KeyColor, SECTION, RowKind::Segmented, "Key Colour",
                      "The colour Virtual Desktop or OBS removes to show your room.",
                      {{"Green", 0.0f, "The usual key colour."},
                       {"Blue", 1.0f, "For games with a lot of green."},
                       {"Magenta", 2.0f, "For games with a lot of green and blue."}}),
           SettingStore::VRFile, PASSTHROUGH_DISPLAY),
      With(MakeChoice(WindowScale, SECTION, RowKind::Segmented, "Window Scale",
                      "The size of text and buttons in Boto VR's window.",
                      {{"100%", 100.0f}, {"150%", 150.0f}, {"200%", 200.0f}}),
           SettingStore::Global, RowDisplay::Any, Applies::NextStart),
      MakeRow(MenuPausesGame, SECTION, RowKind::Switch, "Menu Pauses Game",
              "Pauses the game while this menu is open."),
      MakeRow(PointerBeams, SECTION, RowKind::Switch, "Pointer Beams",
              "Shows where the controllers point during a game, not only in the menu."),
      MakeRow(Messages, SECTION, RowKind::Switch, "Messages",
              "Shows short messages, for example Quick Saved."),
      MakeRow(MenuSounds, SECTION, RowKind::Switch, "Menu Sounds",
              "Plays a sound when you point at, switch or toggle a menu control."),
      With(MakeChoice(FramePacing, SECTION, RowKind::Segmented, "Frame Pacing",
                      "How often a picture is shown.",
                      {{"Every Refresh", 1.0f, "A picture at each refresh of the headset."},
                       {"Match Game", 0.0f, "One picture for each frame of the game."}}),
           SettingStore::VRFile),
      With(MakeChoice(RefreshRate, SECTION, RowKind::Dropdown, "Refresh Rate",
                      "The headset's refresh rate, smoothest at a multiple of the game's frame "
                      "rate.",
                      {{"Off", ToNumber(Config::GFX_VR_REQUESTED_REFRESH_RATE_AUTO),
                        "Leaves the headset's rate as it is."},
                       {"60 Hz", ToNumber(Config::GFX_VR_REQUESTED_REFRESH_RATE_60)},
                       {"72 Hz", ToNumber(Config::GFX_VR_REQUESTED_REFRESH_RATE_72)},
                       {"90 Hz", ToNumber(Config::GFX_VR_REQUESTED_REFRESH_RATE_90)},
                       {"120 Hz", ToNumber(Config::GFX_VR_REQUESTED_REFRESH_RATE_120)}}),
           SettingStore::VRFile, RowDisplay::Any, Applies::NextGame),
      MakeChoice(FastForwardSpeed, SECTION, RowKind::Segmented, "Fast Forward Speed",
                 "How fast Fast Forward runs the game.",
                 {{"150%", 150.0f}, {"200%", 200.0f}, {"300%", 300.0f}, {"400%", 400.0f}}),
      With(MakeChoice(FastForwardAudio, SECTION, RowKind::Segmented, "Fast Forward Audio",
                      "How the sound plays while fast forwarding.",
                      {{"Sped Up", 0.0f, "The sound plays faster and higher."},
                       {"Normal Pitch", 1.0f, "The sound plays faster at its own pitch."},
                       {"Muted", 2.0f, "No sound while fast forwarding."}}),
           SettingStore::LocalGame),
      MakeHeader(SECTION, "Saves"),
      With(MakeRow(Autosave, SECTION, RowKind::Switch, "Autosave",
                   "Saves on its own as you play and when the game closes."),
           SettingStore::LocalGame),
      With(std::move(every), SettingStore::LocalGame),
      With(MakeSlider(AutosaveKeep, SECTION, AUTOSAVE_KEEP,
                      "How many autosaves the game keeps. The oldest go.", {1.0f, 10.0f, 1.0f},
                      FormatNumber),
           SettingStore::LocalGame),
  };
  // Azahar VR's, for a Wii U game's GamePad.
  rows.insert(rows.begin() + 2,
              With(MakeChoice(MotionControls, SECTION, RowKind::Dropdown, "Motion Controls",
                              "The controller or headset that acts as the GamePad's gyroscope.",
                              {{"Off", 0.0f},
                               {"Right Controller", 1.0f},
                               {"Left Controller", 2.0f},
                               {"Headset", 3.0f}}),
                   SettingStore::VRFile));
  static constexpr std::array SPEEDS{"0.5x", "0.7x", "1x", "1.4x", "2x"};
  SettingRow speed = MakeSlider(CursorSpeed, SECTION, "Cursor Speed",
                                "How far the mouse moves its cursor.", {}, [](float value) {
                                  return std::string(SPEEDS[static_cast<std::size_t>(
                                      std::clamp(std::lround(value), 0l, 4l))]);
                                });
  for (std::size_t i = 0; i < SPEEDS.size(); ++i)
    speed.options.push_back({SPEEDS[i], ToNumber(i)});
  const std::array<SettingRow, 8> touchpad{
      With(MakeChoice(TouchpadTouch, SECTION, RowKind::Dropdown, "Touchpad",
                      "How a gamepad's touchpad touches the Secondary Screen.",
                      {{"Tap for Input", 0.0f, "Your finger on the pad touches the Secondary Screen."},
                       {"Click for Input", 1.0f,
                        "Press the pad to touch the Secondary Screen. Hold it down to drag."}}),
           SettingStore::VRFile),
      With(MakeChoice(TouchpadSide, SECTION, RowKind::Dropdown, "Touchpad Side",
                      "Which touchpad touches the Secondary Screen; with Both, the last one you "
                      "touched does.",
                      {{"Left", 0.0f}, {"Right", 1.0f}, {"Both", 2.0f}}),
           SettingStore::VRFile),
      With(MakeChoice(TouchpadTouchLeft, SECTION, RowKind::Dropdown, "Left Touchpad",
                      "How the left touchpad touches the Secondary Screen.",
                      {{"Tap for Input", 0.0f, "Your finger on the pad touches the Secondary Screen."},
                       {"Click for Input", 1.0f,
                        "Press the pad to touch the Secondary Screen. Hold it down to drag."}}),
           SettingStore::VRFile),
      With(MakeChoice(PointerDot, SECTION, RowKind::Dropdown, "Pointer Dot",
                      "The dot where a touchpad or the mouse points on the Secondary Screen.",
                      {{"Off", 0.0f, "No dot."},
                       {"While Touching", 1.0f, "Shows while your finger is on the pad, and for 2 seconds after the mouse "
                        "moves."},
                       {"Always", 2.0f, "Stays where you last pointed."}}),
           SettingStore::VRFile),
      With(MakeRow(TouchpadRecentre, SECTION, RowKind::Switch, "Touchpad Recentre at Edge",
                   "A drag that reaches the screen's edge lifts and goes on from the middle."),
           SettingStore::VRFile),
      MakeChoice(MouseMode, SECTION, RowKind::Dropdown, "Mouse Mode",
                 "What the mouse does in the headset; hold both buttons for 3 seconds to switch.",
                 {{"Secondary Screen", 0.0f, "Moves a cursor on the Secondary Screen; Left Click touches."},
                  {"Pointer", 1.0f,
                   "Points like a controller: Left Click is its trigger, Right Click its grip."}}),
      std::move(speed),
      MakeRow(MouseRecentre, SECTION, RowKind::Switch, "Mouse Recentre at Edge",
              "A drag that reaches the screen's edge lifts and goes on from the middle.")};
  rows.insert(rows.begin() + 3, touchpad.begin(), touchpad.end());
  // The controls, after Background and Key Color (and Controllers, below).
  rows.insert(rows.begin() + 2,
              MakeRow(L3SwitchesDisplay, SECTION, RowKind::Switch, "L3 Switches Immersive Mode",
                      "Holding L3 for 1 second turns Immersive Mode on or off."));
  // As Azahar VR's, after Background and Key Color. The Frame has its own controllers.
  if (Config::VR_CONTROLLERS_CAN_BE_CHOSEN)
  {
    rows.insert(rows.begin() + 2,
                MakeChoice(Controllers, SECTION, RowKind::Dropdown, "Controllers",
                           "Which controllers the controls, pictures and buttons are for. Automatic uses the ones "
                           "SteamVR reports.",
                           {{"Automatic", 0.0f, "The controllers SteamVR reports."},
                            {"Steam Frame", 1.0f, "The Steam Frame's controllers."},
                            {"Meta Quest", 2.0f, "Touch controllers, of a Quest or a Rift."},
                            {"Valve Index", 3.0f, "Index controllers."},
                            {"Vive XR Elite / Focus 3", 4.0f,
                             "The controllers of a Vive XR Elite or Focus 3."}}));
  }
  // Core/SelfUpdate: release builds only. Before Games: Download Thumbnails follows that one's row
  // (VrMenu).
  if (SelfUpdate::IsAvailable())
  {
    rows.push_back(MakeHeader(SECTION, "Updates"));
    rows.push_back(MakeRow(CheckForUpdates, SECTION, RowKind::Switch, "Check for Updates",
                           "Checks GitHub once a day for a new version."));
  }
  // As Azahar VR's: Download Thumbnails is after it (VrMenu).
  if (UICommon::COVERS_ARE_SHOWN)
  {
    rows.push_back(MakeHeader(SECTION, "Games"));
    rows.push_back(MakeRow(DownloadGameCovers, SECTION, RowKind::Switch, "Download Game Covers",
                           "Downloads covers for new games."));
  }
  return rows;
}

std::vector<SettingRow> MakeGraphicsRows()
{
  using enum SettingId;
  constexpr MenuSection SECTION = MenuSection::Graphics;
  // Foveated Rendering's rings where it follows the eyes, as Azahar VR's.
  SettingRow inner_ring = MakeSlider(FoveationInnerRing, SECTION, "Inner Ring Size",
                                     "Full resolution area around where you look.", {},
                                     FormatPercent);
  SettingRow middle_ring =
      MakeSlider(FoveationMiddleRing, SECTION, "Middle Ring Size",
                 "Outer edge of the middle ring. Everything beyond uses the outer resolution.", {},
                 FormatPercent);
  const auto add_sizes = [](SettingRow* row, u32 low, u32 high) {
    for (u32 pct = low; pct <= high; pct += VR::Foveation::RING_PCT_STEP)
      row->options.push_back({fmt::format("{}%", pct), ToNumber(static_cast<int>(pct))});
  };
  add_sizes(&inner_ring, VR::Foveation::MIN_INNER_PCT, VR::Foveation::MAX_INNER_PCT);
  add_sizes(&middle_ring, VR::Foveation::MIN_MIDDLE_PCT, VR::Foveation::MAX_MIDDLE_PCT);
  const std::vector<SettingOption> RING_RATES = {
      {"Full", 0.0f}, {"1/2", 1.0f}, {"1/4", 2.0f}, {"1/8", 3.0f}, {"1/16", 4.0f}};
  // As Azahar VR's: 3D Depth first, 0 is Off (plain 2D) and greys out the 3D rows under it (GetLock).
  return {
      MakeHeader(SECTION, "Stereoscopic 3D"),
      With(MakeSlider(ScreenDepth, SECTION, "3D Depth",
                      "How strong the 3D is.",
                      {0.0f, 100.0f, 5.0f}, FormatDepth),
           SettingStore::VRFile, RowDisplay::Screen),
      // Azahar VR's, for a Wii U game: the others draw both eyes by themselves.
      With(MakeChoice(Conversion3D, SECTION, RowKind::Segmented, "3D Conversion",
                      "Adds 3D to games that show both eyes the same picture.",
                      {{"Off", ToNumber(VR3DConversion::Off)},
                       {"Z-Buffer 3D", ToNumber(VR3DConversion::ZBuffer),
                        "Fast, but edges around objects can smear."},
                       {"Geometry 3D", ToNumber(VR3DConversion::Geometry),
                        "Cleaner edges, but uses more GPU."}}),
           SettingStore::VRFile, RowDisplay::Screen),
      With(MakeSlider(Convergence, SECTION, "Convergence",
                      "The game distance that sits at the screen. Higher brings more of the world out of it.",
                      {0.0f, Config::GFX_STEREO_CONVERGENCE_MAXIMUM, 1.0f}, FormatNumber),
           SettingStore::LocalGame, RowDisplay::Screen),
      With(MakeSlider(LayerSeparation, SECTION, "Layer Separation",
                      "How far apart the layers are. 0 turns it off.",
                      {0.0f, Config::GFX_VR_LAYER_SEPARATION_MAX, 1.0f}, FormatNumber),
           SettingStore::VRFile, RowDisplay::Screen),
      With(MakeSlider(ScreenHudDepth, SECTION, "HUD Depth",
                      "How far in front of or behind the screen the HUD sits.",
                      {Config::GFX_VR_SCREEN_HUD_DEPTH_MIN, Config::GFX_VR_SCREEN_HUD_DEPTH_MAX,
                       Config::GFX_VR_SCREEN_HUD_DEPTH_STEP},
                      FormatHudShift),
           SettingStore::VRFile, RowDisplay::Screen),
      With(MakeRow(WindowParallax, SECTION, RowKind::Switch, "Window Parallax",
                   "Moving your head sideways slides near things against far ones, like looking through a "
                   "window."),
           SettingStore::VRFile, RowDisplay::Screen),
      // Then Azahar VR's order: Internal Resolution, Dynamic Resolution, Optimize (VrMenu puts it
      // under Dynamic Resolution), Super Resolution, Frame Generation.
      MakeHeader(SECTION, "Picture"),
      With(MakeChoice(InternalResolution, SECTION, RowKind::Dropdown, "Internal Resolution",
                      "How sharp the game is drawn. Higher needs more of the GPU.",
                      {{"Auto", 0.0f}, {"1x", 1.0f}, {"2x", 2.0f}, {"3x", 3.0f}, {"4x", 4.0f}}),
           SettingStore::LocalGame),
      With(MakeRow(DynamicResolution, SECTION, RowKind::Switch, "Dynamic Resolution",
                   "Raises or lowers the resolution to suit how busy the GPU is."),
           SettingStore::VRFile),
      // Azahar VR's Super Resolution, without SGSR 2 (it needs the frames before).
      With(MakeChoice(SuperResolution, SECTION, RowKind::Segmented, "Super Resolution",
                      "Sharpens or upscales the game's picture.",
                      {{"Off", 0.0f},
                       {"AMD CAS", 1.0f, "Sharpens the picture."},
                       {"SGSR 1", 2.0f, "Upscales from the current frame."}}),
           SettingStore::VRFile),
      With(MakeSlider(SuperResolutionSharpness, SECTION, "Sharpness",
                      "How strongly edges are sharpened.", {0.0f, 100.0f, 5.0f},
                      FormatPercent),
           SettingStore::VRFile),
      // Azahar VR's Frame Generation (VR/FrameGen.h), with the player's own Lossless.dll.
      With(MakeChoice(FrameGen, SECTION, RowKind::Segmented, "Frame Generation",
                      "Adds frames with Lossless Scaling Frame Generation (LSFG, Performance "
                      "mode), from your own Lossless.dll.",
                      {{"Off", 0.0f},
                       {"2x", 1.0f, "Doubles the frame rate."},
                       {"3x", 2.0f, "Triples the frame rate."},
                       {"60", 3.0f, "Adds frames up to 60 FPS."},
                       {"90", 4.0f, "Adds frames up to 90 FPS."},
                       {"120", 5.0f, "Adds frames up to 120 FPS."}}),
           SettingStore::VRFile, RowDisplay::Screen),
      With(MakeSlider(FrameGenFlow, SECTION, "Flow Scale",
                      "How finely LSFG tracks motion; lower uses less GPU.",
                      {25.0f, 100.0f, 5.0f}, FormatPercent),
           SettingStore::VRFile, RowDisplay::Screen),
      With(MakeChoice(TextureFiltering, SECTION, RowKind::Dropdown, "Texture Filtering",
                      "How textures are filtered.",
                      {{"Default", ToNumber(TextureFilteringMode::Default),
                        "The game's own filtering."},
                       {"Nearest", ToNumber(TextureFilteringMode::Nearest), "Shows sharp pixels."},
                       {"Linear", ToNumber(TextureFilteringMode::Linear),
                        "Smooths the textures."}}),
           SettingStore::LocalGame),
      With(MakeChoice(AnisotropicFiltering, SECTION, RowKind::Dropdown, "Anisotropic Filtering",
                      "Sharpens textures seen at a slant.",
                      {{"Default", ToNumber(AnisotropicFilteringMode::Default)},
                       {"1x", ToNumber(AnisotropicFilteringMode::Force1x)},
                       {"2x", ToNumber(AnisotropicFilteringMode::Force2x)},
                       {"4x", ToNumber(AnisotropicFilteringMode::Force4x)},
                       {"8x", ToNumber(AnisotropicFilteringMode::Force8x)},
                       {"16x", ToNumber(AnisotropicFilteringMode::Force16x)}}),
           SettingStore::LocalGame),
      With(MakeChoice(AntiAliasing, SECTION, RowKind::Dropdown, "Anti-Aliasing",
                      "Smooths edges, using more of the GPU.",
                      {{"None", 1.0f}, {"2x", 2.0f}, {"4x", 4.0f}, {"8x", 8.0f}}),
           SettingStore::LocalGame),
      With(MakeChoice(ShaderCompilation, SECTION, RowKind::Dropdown, "Shader Compilation",
                      "How new effects are built while you play.",
                      {{"Specialized", ToNumber(ShaderCompilationMode::Synchronous),
                        "Builds each effect when the game first uses it, which can stutter."},
                       {"Exclusive Ubershaders",
                        ToNumber(ShaderCompilationMode::SynchronousUberShaders),
                        "No stutter, but needs much more of the GPU."},
                       {"Hybrid Ubershaders",
                        ToNumber(ShaderCompilationMode::AsynchronousUberShaders),
                        "Less stutter, but needs more of the GPU."},
                       {"Skip Drawing",
                        ToNumber(ShaderCompilationMode::AsynchronousSkipRendering),
                        "No stutter, but skips drawing what is not built yet."}}),
           SettingStore::LocalGame),
      With(MakeRow(WidescreenHack, SECTION, RowKind::Switch, "Widescreen Hack",
                   "Shows more at the sides in games without widescreen, where objects can be "
                   "missing."),
           SettingStore::LocalGame),
      With(MakeRow(SkipEFBAccess, SECTION, RowKind::Switch, "Skip EFB Access from CPU",
                   "Faster, but some effects and game logic need it off."),
           SettingStore::LocalGame),
      With(MakeRow(EFBCopiesToTexture, SECTION, RowKind::Switch, "Store EFB Copies to Texture Only",
                   "Faster, but some effects need it off."),
           SettingStore::LocalGame),
      With(MakeRow(XFBCopiesToTexture, SECTION, RowKind::Switch, "Store XFB Copies to Texture Only",
                   "Faster, but some videos and loading screens need it off."),
           SettingStore::LocalGame),
      // As Azahar VR's: one row. Where the headset tracks the eyes (and the GPU has the shading
      // rate image) it follows them with the rings under it; elsewhere it is fixed
      // (XR_FB_foveation). Immersive only: the screen's picture is never foveated, but a Wii U game's.
      With(MakeChoice(FoveatedRendering, SECTION, RowKind::Dropdown, "Foveated Rendering",
                      "Lowers resolution outside where you look to save GPU time.",
                      {{"Off", 0.0f}, {"Low", 1.0f}, {"Medium", 2.0f}, {"High", 3.0f}}),
           SettingStore::VRFile, RowDisplay::Immersive, Applies::NextGame),
      With(std::move(inner_ring), SettingStore::VRFile, RowDisplay::Immersive),
      With(std::move(middle_ring), SettingStore::VRFile, RowDisplay::Immersive),
      With(MakeChoice(FoveationMiddleRate, SECTION, RowKind::Dropdown, "Middle Ring Resolution",
                      "Detail in the middle ring. Lower fractions save more GPU time.",
                      RING_RATES),
           SettingStore::VRFile, RowDisplay::Immersive),
      With(MakeChoice(FoveationOuterRate, SECTION, RowKind::Dropdown, "Outer Ring Resolution",
                      "Detail past the middle ring. Lower fractions save more GPU time.",
                      RING_RATES),
           SettingStore::VRFile, RowDisplay::Immersive),
      With(MakeRow(FoveateEFB, SECTION, RowKind::Switch, "Foveate the Game's Own Picture",
                   "Also foveates the game's own picture, faster in some games and slower in "
                   "others."),
           SettingStore::VRFile, RowDisplay::Immersive, Applies::NextGame),
      With(MakeRow(SmartFoveatedEFB, SECTION, RowKind::Switch, "Smart Foveated EFB",
                   "Foveates only the parts of the game's picture that get faster with it."),
           SettingStore::VRFile, RowDisplay::Immersive, Applies::NextGame),
      With(MakeSlider(Gamma, SECTION, "Gamma", "Darkens a picture that is too bright.",
                      {Config::GFX_VR_GAMMA_MIN, Config::GFX_VR_GAMMA_MAX,
                       Config::GFX_VR_GAMMA_STEP},
                      FormatGamma),
           SettingStore::VRFile),
      With(MakeChoice(Shader, SECTION, RowKind::Dropdown, "Shader",
                      "A filter over the picture, like CRT or Sepia, or your own from the Shaders "
                      "folder.",
                      {{"Off", 0.0f}}),
           SettingStore::LocalGame),
      MakeHeader(SECTION, "Performance"),
      With(MakeRow(NonBlockingEFBCopies, SECTION, RowKind::Switch, "Non-Blocking EFB Copies",
                   "Does not wait for the GPU when the game copies the picture to memory."),
           SettingStore::VRFile),
      With(MakeRow(NonBlockingPerfQueries, SECTION, RowKind::Switch, "Non-Blocking Perf Queries",
                   "Does not wait for the GPU to answer the game's questions about what was "
                   "drawn."),
           SettingStore::VRFile),
      With(MakeRow(SkipOverwrittenClears, SECTION, RowKind::Switch, "Skip Overwritten Clears",
                   "Leaves out clears of the picture that are drawn over anyway."),
           SettingStore::VRFile, RowDisplay::Immersive),
      With(MakeRow(SplitGpuWork, SECTION, RowKind::Switch, "Split GPU Work",
                   "At 3x and above, sends each frame to the GPU in parts, for a headset that "
                   "freezes at a high Internal Resolution."),
           SettingStore::VRFile),
      With(MakeRow(VulkanRecordingWorker, SECTION, RowKind::Switch, "Vulkan Recording Worker",
                   "Records Vulkan draws on a helper thread to take work off the video thread."),
           SettingStore::Global, RowDisplay::Any, Applies::NextGame),
      With(MakeRow(PinEmulationThreads, SECTION, RowKind::Switch, "Pin Emulation Threads",
                   "Keeps the main emulation threads on the fastest CPU cores."),
           SettingStore::Global, RowDisplay::Any, Applies::NextGame),
      With(MakeRow(PerformanceHint, SECTION, RowKind::Switch, "Performance Hint",
                   "Asks the VR runtime for high CPU and GPU speed, if it offers that."),
           SettingStore::Global, RowDisplay::Any, Applies::NextGame),
      MakeRow(PerformanceLog, SECTION, RowKind::Switch, "Performance Log",
              "Writes a line a second to perf.csv in the Logs folder."),
      // Last, as in Azahar VR's Graphics.
      With(MakeRow(MotionClarity, SECTION, RowKind::Switch, "Black Frame Insertion",
                   "A black frame after each picture, for clearer motion at 120 Hz."),
           SettingStore::VRFile, RowDisplay::Screen),
  };
}

// A slider with its switch in front of it in the table and at the end of its row in the menu.
void AddOptionalSlider(std::vector<SettingRow>* rows, SettingId on, SettingRow slider,
                       std::string tooltip)
{
  SettingRow enable =
      MakeRow(on, slider.section, RowKind::Switch, slider.label, std::move(tooltip));
  enable.store = slider.store;
  enable.display = slider.display;
  enable.in_next_row = true;
  slider.turned_on_by = on;
  rows->push_back(std::move(enable));
  rows->push_back(std::move(slider));
}

std::vector<SettingRow> MakeImmersiveRows()
{
  using enum SettingId;
  constexpr MenuSection SECTION = MenuSection::Immersive;
  constexpr RowDisplay DISPLAY = RowDisplay::Immersive;
  std::vector<SettingRow> rows;
  // The display (GFX_VR_PRESENTATION_MODE): On is Immersive, Off Stereoscopic 3D.
  rows.push_back(With(MakeRow(ImmersiveMode, SECTION, RowKind::Switch, "Immersive Mode",
                              "The game camera follows your head."),
                      SettingStore::VRFile));
  SettingRow world = With(
      MakeSlider(WorldScale, SECTION, "World Scale",
                 "How big the game world feels: higher makes it smaller.",
                 {Config::GFX_VR_UNITS_PER_METER_MIN, Config::GFX_VR_UNITS_PER_METER_MAX,
                  Config::GFX_VR_UNITS_PER_METER_STEP},
                 FormatWorldScale),
      SettingStore::VRFile, DISPLAY);
  world.exponential = true;
  rows.push_back(std::move(world));
  rows.push_back(
      With(MakeSlider(Strength3D, SECTION, "3D Depth",
                      "How strong the 3D is.",
                      {Config::GFX_VR_STEREO_SEPARATION_MIN, Config::GFX_VR_STEREO_SEPARATION_MAX,
                       Config::GFX_VR_STEREO_SEPARATION_STEP},
                      FormatPercent),
           SettingStore::VRFile, DISPLAY));
  AddOptionalSlider(
      &rows, LeanBackOn,
      With(MakeSlider(LeanBack, SECTION, "Lean Back", "Above 0 leans back, below 0 leans forward.",
                      {Config::GFX_VR_LEAN_BACK_ANGLE_MIN, Config::GFX_VR_LEAN_BACK_ANGLE_MAX,
                       Config::GFX_VR_LEAN_BACK_ANGLE_STEP},
                      FormatDegrees),
           SettingStore::VRFile, DISPLAY),
      "Tilts the camera, for games with a tilted view.");
  AddOptionalSlider(
      &rows, CameraForwardOn,
      With(MakeSlider(CameraForward, SECTION, "Camera Forward",
                      "Above 0 is forward, below 0 is back.",
                      {Config::GFX_VR_CAMERA_FORWARD_MIN, Config::GFX_VR_CAMERA_FORWARD_MAX,
                       Config::GFX_VR_CAMERA_FORWARD_STEP},
                      FormatMeters),
           SettingStore::VRFile, DISPLAY),
      "Moves the camera forward or back.");
  AddOptionalSlider(
      &rows, CameraHeightOn,
      With(MakeSlider(CameraHeight, SECTION, "Camera Height", "Above 0 is up, below 0 is down.",
                      {Config::GFX_VR_CAMERA_HEIGHT_MIN, Config::GFX_VR_CAMERA_HEIGHT_MAX,
                       Config::GFX_VR_CAMERA_HEIGHT_STEP},
                      FormatMeters),
           SettingStore::VRFile, DISPLAY),
      "Moves the camera up or down.");
  rows.push_back(With(MakeRow(CameraAnchor, SECTION, RowKind::Switch, "Camera Anchor",
                              "Puts the camera on something in the game, for example a character's "
                              "head. Only in games with an anchor set up."),
                      SettingStore::VRFile, DISPLAY));
  rows.push_back(With(MakeChoice(HeadTracking, SECTION, RowKind::Dropdown, "Head Tracking",
                                 "Which head movements move the camera.",
                                 {{"Turn and Move", ToNumber(OpenXRTrackingMode::Full6DoF)},
                                  {"Turn Only", ToNumber(OpenXRTrackingMode::Rotation3DoF)},
                                  {"Off", ToNumber(OpenXRTrackingMode::None)}}),
                      SettingStore::VRFile, DISPLAY));
  rows.push_back(With(
      MakeSlider(HudLayerSeparation, SECTION, "HUD Layer Separation",
                 "Spreads the HUD's layers apart in depth, leaving flat menus and videos flat.",
                 {Config::GFX_VR_HUD_THICKNESS_MIN, Config::GFX_VR_HUD_THICKNESS_MAX,
                  Config::GFX_VR_HUD_THICKNESS_STEP},
                 FormatHudDepth),
      SettingStore::VRFile, DISPLAY));
  rows.push_back(With(MakeRow(RemoveBars, SECTION, RowKind::Switch, "Remove Cinematic Bars",
                              "Removes the black bars at the top and bottom."),
                      SettingStore::VRFile, DISPLAY));
  rows.push_back(With(MakeRow(ScreenWhileZoomed, SECTION, RowKind::Switch, "Screen While Zoomed",
                              "Shows the game on a screen while it zooms in, as through a scope."),
                      SettingStore::VRFile, DISPLAY));
  rows.push_back(With(MakeRow(DolphinXRRenderFixes, SECTION, RowKind::Switch,
                              "dolphinXR Rendering Fixes",
                              "dolphinXR's fixes for games drawn upside down, with far depth, a "
                              "moved scene or picture copies."),
                      SettingStore::VRFile, DISPLAY));
  rows.push_back(With(MakeRow(HeadCPUCull, SECTION, RowKind::Switch, "Head-Cone CPU Culling",
                              "Leaves out what is outside your headset's view, so there is "
                              "less to draw."),
                      SettingStore::VRFile, DISPLAY));
  rows.push_back(With(MakeRow(WiimoteMotionModel, SECTION, RowKind::Switch,
                              "dolphinXR Wii Remote Motion",
                              "The VR controllers' Wii Remote motion and pointer from dolphinXR."),
                      SettingStore::VRFile));
  rows.push_back(With(MakeSlider(WiimoteMotionPitch, SECTION, "Wii Remote Pitch",
                                 "How far the controller's Wii Remote is tilted.",
                                 {-45.0f, 45.0f, 1.0f}, FormatDegrees),
                      SettingStore::VRFile));
  rows.push_back(With(MakeRow(PerEyeScreenCopies, SECTION, RowKind::Switch,
                              "Screen Copies Follow Each Eye",
                              "Moves small distorted screen-copy effects (like Metroid Prime "
                              "charged shots) to match each eye."),
                      SettingStore::VRFile, DISPLAY));
  rows.push_back(With(MakeRow(SkipBackgroundFill, SECTION, RowKind::Switch, "Skip Background Fill",
                              "Leaves out flat full-screen fills behind the scene."),
                      SettingStore::VRFile, DISPLAY));
  return rows;
}

// Accounts and what comes from them.
std::vector<SettingRow> MakeOnlineRows()
{
#ifdef USE_RETRO_ACHIEVEMENTS
  using enum SettingId;
  constexpr MenuSection SECTION = MenuSection::Online;
  return {
      MakeHeader(SECTION, "RetroAchievements"),
      MakeRow(Achievements, SECTION, RowKind::Switch, "Achievements",
              "Earns achievements in games with your RetroAchievements account."),
      With(MakeRow(AchievementsHardcore, SECTION, RowKind::Switch, "Hardcore Mode",
                   "Turns off save states, cheats, VR patches and switching between VR and Flat."),
           SettingStore::Global, RowDisplay::Any, Applies::NextGame),
      MakeRow(AchievementPopUps, SECTION, RowKind::Switch, "Pop-Ups",
              "Shows a pop-up when you unlock an achievement."),
      MakeChoice(AchievementPopUpPosition, SECTION, RowKind::Dropdown, "Pop-Up Position",
                 "Where the pop-ups show.",
                 {{"Top Left", 0.0f},
                  {"Top Middle", 1.0f},
                  {"Top Right", 2.0f},
                  {"Centre", 3.0f},
                  {"Bottom Left", 4.0f},
                  {"Bottom Middle", 5.0f},
                  {"Bottom Right", 6.0f}}),
      MakeRow(AchievementProgress, SECTION, RowKind::Switch, "Progress",
              "Shows a bar when you get closer to an achievement."),
      MakeRow(AchievementChallenges, SECTION, RowKind::Switch, "Challenges",
              "Shows a challenge's badge for a few seconds when it starts."),
      MakeRow(LeaderboardTimer, SECTION, RowKind::Switch, "Leaderboard Attempts",
              "Shows your time or score during a leaderboard attempt."),
  };
#else
  return {};
#endif
}

std::vector<SettingRow> MakeStatsRows()
{
  using enum SettingId;
  constexpr MenuSection SECTION = MenuSection::Stats;
  return {
      MakeRow(ShowStats, SECTION, RowKind::Switch, "Show Stats", "Shows the stats while you play."),
      MakeChoice(StatsPosition, SECTION, RowKind::Segmented, "Stats Position",
                 "Where the stats show: in front of you, or on your left wrist.",
                 {{"In Front", 0.0f}, {"On Wrist", 1.0f}}),
  };
}

// Edit Controls' own row, at the start of its bar (as Azahar VR's device setting).
std::vector<SettingRow> MakeEditControlsRows()
{
  return {MakeRow(SettingId::ShareButtons, MenuSection::EditControls, RowKind::Switch,
                  "Share Buttons", "Lets one button press several controls instead of swapping them.")};
}

// ---- The config behind them ----

struct Binding
{
  SettingId id = SettingId::None;
  const Config::Location* location = nullptr;
  SettingStore store = SettingStore::Global;
  std::function<float()> read;
  std::function<float()> read_base;
  std::function<void(float, SettingScope, bool)> write;
  std::function<void()> use_global;
};

template <typename T>
Binding Bind(SettingId id, const Config::Info<T>& info)
{
  const SettingStore store = GetSettingRow(id).store;
  return {id,
          &info.GetLocation(),
          store,
          [&info] { return ToNumber(Config::Get(info)); },
          [&info] { return ToNumber(Config::GetBase(info)); },
          [&info, store](float number, SettingScope scope, bool save) {
            const T value = FromNumber<T>(number);
            if (store == SettingStore::Global || scope == SettingScope::Global)
              GameSettingScope::SetGlobal(info, value, store);
            else
              GameSettingScope::SetForGame(info, value, store, save);
          },
          [&info, store] { GameSettingScope::UseGlobal(info, store); }};
}

// On where the setting is off.
Binding BindInverted(SettingId id, const Config::Info<bool>& info)
{
  const auto invert = [](float value) { return value != 0.0f ? 0.0f : 1.0f; };
  const Binding plain = Bind(id, info);
  Binding binding = plain;
  binding.read = [plain, invert] { return invert(plain.read()); };
  binding.read_base = [plain, invert] { return invert(plain.read_base()); };
  binding.write = [plain, invert](float value, SettingScope scope, bool save) {
    plain.write(invert(value), scope, save);
  };
  return binding;
}

// Immersive Mode is the display, GFX_VR_PRESENTATION_MODE: On is Immersive, Off Stereoscopic 3D
// (the values the Display row wrote, so saved ones and a game's own stay). The display that is
// shown stays until it is switched (QueueSwitchMode).
Binding BindImmersiveMode()
{
  Binding display = Bind(SettingId::ImmersiveMode, Config::GFX_VR_PRESENTATION_MODE);
  display.use_global = [location = display.location] {
    if (GameSettingScope::IsGameRunning() &&
        GameSettingScope::HasOwnValue(*location, SettingStore::VRFile))
    {
      GameSettingScope::RemoveFromVRFile(*location);
    }
  };
  const auto is_immersive = [](float mode) {
    return mode == ToNumber(OpenXRPresentationMode::Immersive) ? 1.0f : 0.0f;
  };
  Binding binding = display;
  binding.read = [display, is_immersive] { return is_immersive(display.read()); };
  binding.read_base = [display, is_immersive] { return is_immersive(display.read_base()); };
  binding.write = [display](float on, SettingScope scope, bool save) {
    display.write(ToNumber(on != 0.0f ? OpenXRPresentationMode::Immersive :
                                        OpenXRPresentationMode::StereoScreen),
                  scope, save);
  };
  return binding;
}

// The shaders in Sys that suit a headset, in the menu's order (no HDR, lens or window-size ones),
// by file name, with their names in the menu.
struct BundledShader
{
  const char* file;
  const char* label;
  const char* tooltip;
};
constexpr std::array BUNDLED_SHADERS{
    BundledShader{"CRT", "CRT", "Scanlines and a light shadow mask, like an old TV."},
    BundledShader{"FXAA", "FXAA", "Smooths jagged edges."},
    BundledShader{"32bit", "32-bit Colour", "Larger pixels and fewer colours."},
    BundledShader{"16bit", "16-bit Colour", "Even larger pixels and fewer colours."},
    BundledShader{"grayscale", "Grayscale", "Black and white."},
    BundledShader{"sepia", "Sepia", "Brown tones, like an old photo."},
};

const BundledShader* FindBundledShader(std::string_view file)
{
  const auto it = std::ranges::find_if(
      BUNDLED_SHADERS, [file](const BundledShader& shader) { return file == shader.file; });
  return it != BUNDLED_SHADERS.end() ? &*it : nullptr;
}

// The shader names (no extension) of a folder.
std::vector<std::string> ShaderNames(const std::string& folder)
{
  std::vector<std::string> names;
  for (const std::string& path : Common::DoFileSearch(folder, ".glsl"))
  {
    std::string name;
    SplitPath(path, nullptr, &name, nullptr);
    names.push_back(std::move(name));
  }
  return names;
}

// What the Shader row offers now. Host thread: reads the folders.
std::vector<std::string> ListShaders()
{
  const std::vector<std::string> user = ShaderNames(File::GetUserPath(D_SHADERS_IDX));
  std::vector<std::string> own;
  std::vector<std::string> bundled;
  for (const std::string& name : VideoCommon::PostProcessing::GetShaderList())
    (Common::Contains(user, name) ? own : bundled).push_back(name);
  return PickShaders(own, bundled,
                     {Config::Get(Config::GFX_ENHANCE_POST_SHADER),
                      Config::GetBase(Config::GFX_ENHANCE_POST_SHADER)});
}

float ShaderNumber(const std::vector<std::string>& shaders, const std::string& name)
{
  if (name.empty())
    return 0.0f;
  const auto it = std::ranges::find(shaders, name);
  return it != shaders.end() ? ToNumber(it - shaders.begin() + 1) : -1.0f;
}

// The post-processing shader: a name in the config, its place in ListShaders in the menu.
// ReadSettings gives it its numbers.
Binding BindShader()
{
  const Config::Info<std::string>& info = Config::GFX_ENHANCE_POST_SHADER;
  const SettingStore store = GetSettingRow(SettingId::Shader).store;
  return {SettingId::Shader,
          &info.GetLocation(),
          store,
          [] { return 0.0f; },
          [] { return 0.0f; },
          [&info, store](float number, SettingScope scope, bool save) {
            const std::vector<std::string> shaders = ListShaders();
            const auto at = static_cast<std::size_t>(std::lround(number));
            if (number < 0.0f || at > shaders.size())
              return;
            const std::string name = at == 0 ? std::string() : shaders[at - 1];
            if (store == SettingStore::Global || scope == SettingScope::Global)
              GameSettingScope::SetGlobal(info, name, store);
            else
              GameSettingScope::SetForGame(info, name, store, save);
          },
          [&info, store] { GameSettingScope::UseGlobal(info, store); }};
}

// Foveated Rendering's level. A game's file from before it was one row can still have the old
// Eye-Tracked Foveation switch on (Medium when the level is Off, SConfig's FoveationLevelOf): a
// level chosen for the game takes it out, so Off stays Off.
Binding BindFoveatedRendering()
{
  Binding binding = Bind(SettingId::FoveatedRendering, Config::GFX_VR_FOVEATION_LEVEL);
  // A level sets its rings too, as Azahar VR's: they are what the eye-tracked one draws with.
  const std::array<Binding, 4> rings{
      Bind(SettingId::FoveationInnerRing, Config::GFX_VR_FOVEATION_INNER_RING),
      Bind(SettingId::FoveationMiddleRing, Config::GFX_VR_FOVEATION_MIDDLE_RING),
      Bind(SettingId::FoveationMiddleRate, Config::GFX_VR_FOVEATION_MIDDLE_RATE),
      Bind(SettingId::FoveationOuterRate, Config::GFX_VR_FOVEATION_OUTER_RATE)};
  binding.write = [level = binding.write, rings](float number, SettingScope scope, bool save) {
    level(number, scope, save);
    if (const auto preset = Foveation::PresetRings(static_cast<int>(std::lround(number))))
    {
      rings[0].write(static_cast<float>(preset->inner_pct), scope, save);
      rings[1].write(static_cast<float>(preset->middle_pct), scope, save);
      rings[2].write(static_cast<float>(preset->middle_rate), scope, save);
      rings[3].write(static_cast<float>(preset->outer_rate), scope, save);
    }
    const Config::Location& old = Config::GFX_VR_EYE_TRACKED_FOVEATION.GetLocation();
    if (save && GameSettingScope::IsGameRunning() &&
        GameSettingScope::HasOwnValue(old, SettingStore::VRFile))
    {
      GameSettingScope::RemoveFromVRFile(old);
    }
  };
  return binding;
}

// Aspect Ratio's shapes are Custom (Stretch) with their width and height.
Binding BindAspectRatio()
{
  const Binding mode = Bind(SettingId::AspectRatio, Config::GFX_ASPECT_RATIO);
  // The row's key is the mode's (Tools/check-vr-menu.py).
  constexpr SettingId SHAPE = SettingId::AspectRatio;
  const Binding width = Bind(SHAPE, Config::GFX_CUSTOM_ASPECT_RATIO_WIDTH);
  const Binding height = Bind(SHAPE, Config::GFX_CUSTOM_ASPECT_RATIO_HEIGHT);
  const auto value = [](float aspect, float w, float h) {
    return AspectRatioValue(static_cast<AspectMode>(std::lround(aspect)),
                            static_cast<int>(std::lround(w)), static_cast<int>(std::lround(h)));
  };
  Binding binding = mode;
  binding.read = [=] { return value(mode.read(), width.read(), height.read()); };
  binding.read_base = [=] {
    return value(mode.read_base(), width.read_base(), height.read_base());
  };
  binding.write = [=](float number, SettingScope scope, bool save) {
    const std::optional<std::pair<int, int>> shape = AspectRatioShape(number);
    if (!shape)
    {
      mode.write(number, scope, save);
      return;
    }
    width.write(ToNumber(shape->first), scope, save);
    height.write(ToNumber(shape->second), scope, save);
    mode.write(ToNumber(AspectMode::CustomStretch), scope, save);
  };
  binding.use_global = [=] {
    mode.use_global();
    width.use_global();
    height.use_global();
  };
  return binding;
}

// Background: Black, Passthrough or Chroma Key. Unset, Passthrough says; Passthrough is written
// with it, for the code that reads that.
Binding BindBackground()
{
  const Binding background = Bind(SettingId::Background, Config::GFX_VR_BACKGROUND);
  // The row's key is Background's (Tools/check-vr-menu.py).
  constexpr SettingId KEY = SettingId::Background;
  const Binding passthrough = Bind(KEY, Config::GFX_VR_PASSTHROUGH);
  const auto value = [](float choice, float on) {
    return ToNumber(Config::VRBackgroundOf(static_cast<int>(std::lround(choice)), on != 0.0f));
  };
  Binding binding = background;
  binding.read = [=] { return value(background.read(), passthrough.read()); };
  binding.read_base = [=] { return value(background.read_base(), passthrough.read_base()); };
  binding.write = [=](float number, SettingScope scope, bool save) {
    passthrough.write(std::lround(number) == 1 ? 1.0f : 0.0f, scope, save);
    background.write(number, scope, save);
  };
  binding.use_global = [=] {
    background.use_global();
    passthrough.use_global();
  };
  return binding;
}

#ifdef USE_RETRO_ACHIEVEMENTS
// The client runs only while Achievements is on. Host thread, as every write.
Binding BindAchievements()
{
  Binding binding = Bind(SettingId::Achievements, Config::RA_ENABLED);
  binding.write = [plain = binding.write](float on, SettingScope scope, bool save) {
    plain(on, scope, save);
    if (on != 0.0f)
      AchievementManager::GetInstance().Init(nullptr);
    else
      AchievementManager::GetInstance().Shutdown();
  };
  return binding;
}
#endif

const std::vector<Binding>& GetBindings()
{
  static const std::vector<Binding> bindings{
      Bind(SettingId::Distance, Config::GFX_VR_SCREEN_DISTANCE),
      Bind(SettingId::Size, Config::GFX_VR_SCREEN_SIZE),
      Bind(SettingId::ScreenCurve, Config::GFX_VR_SCREEN_CURVE),
      BindAspectRatio(),
      Bind(SettingId::LockScreen, Config::GFX_VR_LOCK_SCREEN),
      Bind(SettingId::ScreenLayout, Config::GFX_VR_SCREEN_LAYOUT),
      Bind(SettingId::ScreenGap, Config::GFX_VR_SCREEN_GAP),
      Bind(SettingId::WristScreenSize, Config::GFX_VR_WRIST_SCREEN_SIZE),
      Bind(SettingId::WristScreenOpacity, Config::GFX_VR_WRIST_SCREEN_OPACITY),
      Bind(SettingId::WristScreenAngle, Config::GFX_VR_WRIST_SCREEN_ANGLE),
      Bind(SettingId::WristScreenArm, Config::GFX_VR_WRIST_SCREEN_ARM),
      Bind(SettingId::MotionControls, Config::GFX_VR_MOTION_CONTROLS),
      Bind(SettingId::TouchpadTouch, Config::GFX_VR_TOUCHPAD_TOUCH),
      Bind(SettingId::TouchpadSide, Config::GFX_VR_TOUCHPAD_SIDE),
      Bind(SettingId::TouchpadTouchLeft, Config::GFX_VR_TOUCHPAD_TOUCH_LEFT),
      Bind(SettingId::PointerDot, Config::GFX_VR_POINTER_DOT),
      Bind(SettingId::TouchpadRecentre, Config::GFX_VR_TOUCHPAD_RECENTRE),
      Bind(SettingId::MouseMode, Config::GFX_VR_MOUSE_MODE),
      Bind(SettingId::CursorSpeed, Config::GFX_VR_CURSOR_SPEED),
      Bind(SettingId::MouseRecentre, Config::GFX_VR_MOUSE_RECENTRE),
      Bind(SettingId::SecondaryScreenSize, Config::GFX_VR_SECONDARY_SCREEN_SIZE),
      Bind(SettingId::DetachScreens, Config::GFX_VR_DETACH_SCREENS),
      Bind(SettingId::SwapScreens, Config::GFX_VR_SWAP_SCREENS),
      Bind(SettingId::HideSecondaryScreen, Config::GFX_VR_HIDE_SECONDARY_SCREEN),
      Bind(SettingId::GazeDimSecondary, Config::GFX_VR_GAZE_DIM_SECONDARY),
      Bind(SettingId::GazeDimAmount, Config::GFX_VR_GAZE_DIM_AMOUNT),
      Bind(SettingId::VirtualScreen, Config::GFX_VR_VIRTUAL_SCREEN),
      Bind(SettingId::WindowScale, Config::MAIN_INTERFACE_WINDOW_SCALE),
      BindBackground(),
      Bind(SettingId::KeyColor, Config::GFX_VR_CHROMA_KEY_COLOR),
      Bind(SettingId::Controllers, Config::GFX_VR_CONTROLLERS),
      Bind(SettingId::FastForwardSpeed, Config::MAIN_FAST_FORWARD_SPEED),
      Bind(SettingId::MenuPausesGame, Config::GFX_VR_MENU_PAUSES_GAME),
      Bind(SettingId::MotionClarity, Config::GFX_VR_MOTION_CLARITY),
      Bind(SettingId::FrameGen, Config::GFX_VR_FRAME_GEN),
      Bind(SettingId::FrameGenFlow, Config::GFX_VR_FRAME_GEN_FLOW),
      Bind(SettingId::PointerBeams, Config::GFX_VR_POINTER_BEAMS),
      Bind(SettingId::Messages, Config::GFX_VR_TOASTS),
      Bind(SettingId::FramePacing, Config::GFX_VR_EAGER_HEARTBEAT),
      Bind(SettingId::RefreshRate, Config::GFX_VR_REQUESTED_REFRESH_RATE),
      Bind(SettingId::Autosave, Config::MAIN_AUTOSAVE_ENABLED),
      Bind(SettingId::AutosaveEvery, Config::MAIN_AUTOSAVE_MINUTES),
      Bind(SettingId::AutosaveKeep, Config::MAIN_AUTOSAVE_KEEP),
      Bind(SettingId::DownloadGameCovers, Config::MAIN_USE_GAME_COVERS),
      Bind(SettingId::CheckForUpdates, Config::MAIN_CHECK_FOR_UPDATES),
      Bind(SettingId::FastForwardAudio, Config::MAIN_FAST_FORWARD_AUDIO),
      Bind(SettingId::MenuSounds, Config::GFX_VR_MENU_SOUNDS),
      Bind(SettingId::L3SwitchesDisplay, Config::GFX_VR_L3_SWITCHES_DISPLAY),
      Bind(SettingId::ShareButtons, Config::GFX_VR_SHARE_BUTTONS),
      Bind(SettingId::ScreenDepth, Config::GFX_VR_SCREEN_DEPTH),
      Bind(SettingId::Conversion3D, Config::GFX_VR_3D_CONVERSION),
      Bind(SettingId::Convergence, Config::GFX_STEREO_CONVERGENCE),
      Bind(SettingId::LayerSeparation, Config::GFX_VR_LAYER_SEPARATION),
      Bind(SettingId::ScreenHudDepth, Config::GFX_VR_SCREEN_HUD_DEPTH),
      Bind(SettingId::WindowParallax, Config::GFX_VR_WINDOW_PARALLAX),
      Bind(SettingId::InternalResolution, Config::GFX_EFB_SCALE),
      Bind(SettingId::DynamicResolution, Config::GFX_VR_DYNAMIC_RESOLUTION),
      Bind(SettingId::SuperResolution, Config::GFX_VR_SUPER_RESOLUTION),
      Bind(SettingId::SuperResolutionSharpness, Config::GFX_VR_SUPER_RESOLUTION_SHARPNESS),
      Bind(SettingId::TextureFiltering, Config::GFX_ENHANCE_FORCE_TEXTURE_FILTERING),
      Bind(SettingId::AnisotropicFiltering, Config::GFX_ENHANCE_MAX_ANISOTROPY),
      Bind(SettingId::AntiAliasing, Config::GFX_MSAA),
      Bind(SettingId::ShaderCompilation, Config::GFX_SHADER_COMPILATION_MODE),
      Bind(SettingId::WidescreenHack, Config::GFX_WIDESCREEN_HACK),
      BindInverted(SettingId::SkipEFBAccess, Config::GFX_HACK_EFB_ACCESS_ENABLE),
      Bind(SettingId::EFBCopiesToTexture, Config::GFX_HACK_SKIP_EFB_COPY_TO_RAM),
      Bind(SettingId::XFBCopiesToTexture, Config::GFX_HACK_SKIP_XFB_COPY_TO_RAM),
      BindFoveatedRendering(),
      Bind(SettingId::FoveateEFB, Config::GFX_VR_EFB_FOVEATION),
      Bind(SettingId::SmartFoveatedEFB, Config::GFX_VR_SMART_EFB_FOVEATION),
      Bind(SettingId::FoveationInnerRing, Config::GFX_VR_FOVEATION_INNER_RING),
      Bind(SettingId::FoveationMiddleRing, Config::GFX_VR_FOVEATION_MIDDLE_RING),
      Bind(SettingId::FoveationMiddleRate, Config::GFX_VR_FOVEATION_MIDDLE_RATE),
      Bind(SettingId::FoveationOuterRate, Config::GFX_VR_FOVEATION_OUTER_RATE),
      Bind(SettingId::Gamma, Config::GFX_VR_GAMMA),
      BindShader(),
      Bind(SettingId::NonBlockingEFBCopies, Config::GFX_VR_ASYNC_EFB_COPIES),
      Bind(SettingId::NonBlockingPerfQueries, Config::GFX_VR_NON_BLOCKING_PERF_QUERIES),
      Bind(SettingId::SkipOverwrittenClears, Config::GFX_VR_SKIP_OVERWRITTEN_CLEARS),
      Bind(SettingId::SplitGpuWork, Config::GFX_VR_SPLIT_GPU_WORK),
      Bind(SettingId::VulkanRecordingWorker, Config::GFX_VULKAN_RECORDING_WORKER),
      Bind(SettingId::PinEmulationThreads, Config::GFX_VR_PIN_EMULATION_CORES),
      Bind(SettingId::PerformanceHint, Config::GFX_VR_PERFORMANCE_HINT),
      Bind(SettingId::PerformanceLog, Config::GFX_VR_PERF_LOG),
      BindImmersiveMode(),
      Bind(SettingId::WorldScale, Config::GFX_VR_UNITS_PER_METER),
      Bind(SettingId::Strength3D, Config::GFX_VR_STEREO_SEPARATION),
      Bind(SettingId::LeanBackOn, Config::GFX_VR_ENABLE_LEAN_BACK_ANGLE),
      Bind(SettingId::LeanBack, Config::GFX_VR_LEAN_BACK_ANGLE),
      Bind(SettingId::CameraForwardOn, Config::GFX_VR_ENABLE_CAMERA_FORWARD),
      Bind(SettingId::CameraForward, Config::GFX_VR_CAMERA_FORWARD),
      Bind(SettingId::CameraHeightOn, Config::GFX_VR_ENABLE_CAMERA_HEIGHT),
      Bind(SettingId::CameraHeight, Config::GFX_VR_CAMERA_HEIGHT),
      Bind(SettingId::CameraAnchor, Config::GFX_VR_ENABLE_CAMERA_ANCHOR),
      Bind(SettingId::HeadTracking, Config::GFX_VR_TRACKING_MODE),
      Bind(SettingId::HudLayerSeparation, Config::GFX_VR_HUD_THICKNESS),
      Bind(SettingId::RemoveBars, Config::GFX_VR_REMOVE_BARS),
      Bind(SettingId::ScreenWhileZoomed, Config::GFX_VR_SCREEN_WHILE_ZOOMED),
      Bind(SettingId::DolphinXRRenderFixes, Config::GFX_VR_DOLPHINXR_RENDER_FIXES),
      Bind(SettingId::HeadCPUCull, Config::GFX_VR_HEAD_CPU_CULL),
      Bind(SettingId::WiimoteMotionModel, Config::GFX_VR_WIIMOTE_MOTION_MODEL),
      Bind(SettingId::WiimoteMotionPitch, Config::GFX_VR_WIIMOTE_MOTION_PITCH),
      Bind(SettingId::PerEyeScreenCopies, Config::GFX_VR_PER_EYE_SCREEN_COPIES),
      Bind(SettingId::SkipBackgroundFill, Config::GFX_VR_SKIP_BACKGROUND_FILL),
#ifdef USE_RETRO_ACHIEVEMENTS
      BindAchievements(),
      Bind(SettingId::AchievementsHardcore, Config::RA_HARDCORE_ENABLED),
      Bind(SettingId::AchievementPopUps, Config::RA_POPUPS_ENABLED),
      Bind(SettingId::AchievementPopUpPosition, Config::RA_POPUP_POSITION),
      Bind(SettingId::AchievementProgress, Config::RA_PROGRESS_ENABLED),
      Bind(SettingId::AchievementChallenges, Config::RA_CHALLENGE_INDICATORS_ENABLED),
      Bind(SettingId::LeaderboardTimer, Config::RA_LEADERBOARD_TRACKER_ENABLED),
#endif
      Bind(SettingId::ShowStats, Config::GFX_VR_SHOW_STATS),
      Bind(SettingId::StatsPosition, Config::GFX_VR_STATS_POSITION),
  };
  return bindings;
}
}  // namespace

const std::vector<SettingRow>& GetSettingRows()
{
  static const std::vector<SettingRow> rows = [] {
    std::vector<SettingRow> all;
    for (const auto& part : {MakeScreenRows(), MakeGeneralRows(), MakeGraphicsRows(),
                             MakeImmersiveRows(), MakeOnlineRows(), MakeStatsRows(), MakeEditControlsRows()})
      all.insert(all.end(), part.begin(), part.end());
    return all;
  }();
  return rows;
}

const SettingRow& GetSettingRow(SettingId id)
{
  // A row this build leaves out (Controllers off PC VR, Check for Updates off a release build) is
  // still bound (GetBindings): a global one with no choices.
  static const SettingRow left_out{};
  const std::vector<SettingRow>& rows = GetSettingRows();
  const auto it = std::ranges::find(rows, id, &SettingRow::id);
  return it == rows.end() ? left_out : *it;
}

int CountOwnValues(MenuSection section, const SettingState& state)
{
  return static_cast<int>(
      std::ranges::count_if(GetSettingRows(), [&](const SettingRow& row) {
        return row.section == section && row.id != SettingId::None &&
               state.values.own_value[Index(row.id)];
      }));
}

std::string DescribeOwnValues(int count)
{
  if (count == 0)
    return "No Per-Game Values Set";
  return fmt::format("{} Per-Game Value{} Set", count, count == 1 ? "" : "s");
}

float SettingState::Get(SettingId id) const
{
  return (scope == SettingScope::Global ? values.global : values.game)[Index(id)];
}

void SettingState::Set(SettingId id, float value)
{
  const bool global = scope == SettingScope::Global ||
                      GetSettingRow(id).store == SettingStore::Global;
  if (global)
    values.global[Index(id)] = value;
  if (!global || !values.game_value[Index(id)])
    values.game[Index(id)] = value;
}

float StepScreenCurve(float degrees, int steps)
{
  // From between two of them, the next one that way.
  float stepped = degrees;
  for (; steps > 0; --steps)
  {
    const auto it = std::ranges::find_if(SCREEN_CURVES, [&](int c) { return ToNumber(c) > stepped; });
    stepped = it != SCREEN_CURVES.end() ? ToNumber(*it) : ToNumber(SCREEN_CURVES.back());
  }
  for (; steps < 0; ++steps)
  {
    float next = ToNumber(SCREEN_CURVES.front());
    for (const int c : SCREEN_CURVES)
    {
      if (ToNumber(c) < stepped)
        next = ToNumber(c);
    }
    stepped = next;
  }
  return stepped;
}

// An N64 game's picture is drawn by RT64, not by the GameCube's graphics: these are for that one, or
// for the Wii Remote and the VR game patches.
static bool DoesNothingInN64(SettingId id, bool immersive)
{
  switch (id)
  {
  // Immersive draws at the headset's own size.
  case SettingId::InternalResolution:
  case SettingId::DynamicResolution:
    return immersive;
  case SettingId::VirtualScreen:
  case SettingId::LayerSeparation:
  case SettingId::ScreenHudDepth:
  case SettingId::WindowParallax:
  case SettingId::TextureFiltering:
  case SettingId::AnisotropicFiltering:
  case SettingId::AntiAliasing:
  case SettingId::ShaderCompilation:
  case SettingId::WidescreenHack:
  case SettingId::SkipEFBAccess:
  case SettingId::EFBCopiesToTexture:
  case SettingId::XFBCopiesToTexture:
  case SettingId::FoveateEFB:
  case SettingId::SmartFoveatedEFB:
  case SettingId::NonBlockingEFBCopies:
  case SettingId::NonBlockingPerfQueries:
  case SettingId::SkipOverwrittenClears:
  case SettingId::SplitGpuWork:
  case SettingId::CameraAnchor:
  case SettingId::HudLayerSeparation:
  case SettingId::RemoveBars:
  case SettingId::ScreenWhileZoomed:
  case SettingId::DolphinXRRenderFixes:
  case SettingId::HeadCPUCull:
  case SettingId::WiimoteMotionModel:
  case SettingId::WiimoteMotionPitch:
  case SettingId::PerEyeScreenCopies:
  case SettingId::SkipBackgroundFill:
    return true;
  default:
    return false;
  }
}

// A Wii U game's picture comes finished from Cemu, for the screen, and there are no save states.
static bool DoesNothingInWiiU(const SettingRow& row)
{
  switch (row.id)
  {
  case SettingId::InternalResolution:
  case SettingId::DynamicResolution:
  case SettingId::VulkanRecordingWorker:
  case SettingId::Autosave:
  case SettingId::AutosaveEvery:
  case SettingId::AutosaveKeep:
  case SettingId::L3SwitchesDisplay:
    return true;
  default:
    return DoesNothingInN64(row.id, false) || row.section == MenuSection::Immersive;
  }
}

bool IsRowShown(const SettingRow& row, const SettingState& state)
{
  if (state.wiiu && DoesNothingInWiiU(row))
    return false;
  if (state.n64 && DoesNothingInN64(row.id, state.immersive))
    return false;
  switch (row.id)
  {
  // Only a Wii U game has two screens, and only one picture for both eyes.
  case SettingId::Conversion3D:
  case SettingId::ScreenLayout:
  case SettingId::SwapScreens:
  case SettingId::HideSecondaryScreen:
  case SettingId::MotionControls:
  case SettingId::TouchpadTouch:
  case SettingId::PointerDot:
  case SettingId::TouchpadRecentre:
    return state.wiiu;
  case SettingId::MouseMode:
    return state.has_mouse;
  // Import Lossless.dll is under Frame Generation, so it goes too.
  case SettingId::FrameGen:
  case SettingId::FrameGenFlow:
    return state.can_frame_gen;
  case SettingId::PinEmulationThreads:
    return state.can_pin_threads;
  case SettingId::WindowScale:
    return state.has_window_scale;
  case SettingId::CursorSpeed:
    return state.has_mouse && (state.wiiu || state.Get(SettingId::MouseMode) == 1.0f);
  case SettingId::MouseRecentre:
    return state.has_mouse && state.wiiu && state.Get(SettingId::MouseMode) == 0.0f;
  case SettingId::TouchpadSide:
    return state.wiiu && state.has_two_touchpads;
  case SettingId::TouchpadTouchLeft:
    return state.wiiu && state.has_two_touchpads && state.Get(SettingId::TouchpadSide) == 2.0f;
  case SettingId::ScreenGap:
  case SettingId::SecondaryScreenSize:
  case SettingId::DetachScreens:
    return state.wiiu && state.Get(SettingId::ScreenLayout) != 2.0f;
  case SettingId::GazeDimSecondary:
    return state.wiiu && state.has_eye_gaze;
  case SettingId::GazeDimAmount:
    return state.wiiu && state.has_eye_gaze && state.IsOn(SettingId::GazeDimSecondary);
  case SettingId::WristScreenSize:
  case SettingId::WristScreenOpacity:
  case SettingId::WristScreenAngle:
  case SettingId::WristScreenArm:
    return state.wiiu && state.Get(SettingId::ScreenLayout) == 2.0f;
  // The rings, while Foveated Rendering is on and follows the eyes (as Azahar VR's, under it).
  case SettingId::FoveationInnerRing:
  case SettingId::FoveationMiddleRing:
  case SettingId::FoveationMiddleRate:
  case SettingId::FoveationOuterRate:
    return (state.wiiu ? state.can_foveate : state.can_eye_track) &&
           state.IsOn(SettingId::FoveatedRendering);
  default:
    return true;
  }
}

// A Wii U game has it on its screen.
static bool IsFoveation(SettingId id)
{
  return id == SettingId::FoveatedRendering || id == SettingId::FoveationInnerRing ||
         id == SettingId::FoveationMiddleRing || id == SettingId::FoveationMiddleRate ||
         id == SettingId::FoveationOuterRate;
}

Lock GetLock(const SettingRow& row, const SettingState& state)
{
  if (row.display == RowDisplay::Screen && state.immersive)
    return Lock::ScreenOnly;
  if (row.display == RowDisplay::Immersive && !state.immersive &&
      !(state.wiiu && IsFoveation(row.id)))
    return Lock::ImmersiveOnly;
  if (row.id == SettingId::ImmersiveMode && !state.can_switch_mode)
    return Lock::DisplayFixed;
  // 3D Depth Off is plain 2D: the rest of Stereoscopic 3D does nothing.
  if ((row.id == SettingId::Convergence || row.id == SettingId::ScreenHudDepth ||
       row.id == SettingId::LayerSeparation || row.id == SettingId::WindowParallax ||
       row.id == SettingId::Conversion3D) &&
      Config::IsVRScreenDepthOff(state.Get(SettingId::ScreenDepth)))
  {
    return Lock::DepthOff;
  }
  if (row.id == SettingId::Convergence && state.wiiu &&
      state.Get(SettingId::Conversion3D) == ToNumber(VR3DConversion::Off))
  {
    return Lock::ConversionOff;
  }
  if (row.id == SettingId::ScreenCurve && !state.can_curve)
    return Lock::CannotCurve;
  // Neither fixed (XR_FB_foveation) nor eye-tracked foveation here: it would do nothing.
  if (row.id == SettingId::FoveatedRendering && !state.can_foveate)
    return Lock::CannotFoveate;
  if ((row.id == SettingId::AutosaveEvery || row.id == SettingId::AutosaveKeep) &&
      !state.IsOn(SettingId::Autosave))
  {
    return Lock::AutosaveOff;
  }
  if (row.turned_on_by != SettingId::None && !state.IsOn(row.turned_on_by))
    return Lock::SwitchedOff;
  if (row.id == SettingId::KeyColor && state.Get(SettingId::Background) != 2.0f)
    return Lock::NoChromaKey;
  if (row.id == SettingId::SuperResolutionSharpness && state.Get(SettingId::SuperResolution) == 0.0f)
    return Lock::SuperResolutionOff;
  if (row.id == SettingId::FrameGen && state.IsOn(SettingId::MotionClarity))
    return Lock::BlackFrameInsertionOn;
  if (row.id == SettingId::FrameGenFlow && !state.IsOn(SettingId::FrameGen))
    return Lock::FrameGenOff;
  if (row.section == MenuSection::Online && row.id > SettingId::Achievements &&
      row.id <= SettingId::LeaderboardTimer && !state.IsOn(SettingId::Achievements))
  {
    return Lock::AchievementsOff;
  }
  if (row.id == SettingId::AchievementPopUpPosition && !state.IsOn(SettingId::AchievementPopUps))
  {
    return Lock::PopUpsOff;
  }
  if (row.id != SettingId::None && state.scope == SettingScope::Global &&
      state.values.game_value[Index(row.id)])
  {
    return Lock::GameValue;
  }
  return Lock::None;
}

std::string ExplainLock(Lock lock, const SettingRow& row)
{
  switch (lock)
  {
  case Lock::GameValue:
    return "This game has its own value: choose Per-Game to change it.";
  case Lock::ScreenOnly:
    return "Turn off Immersive Mode to change it.";
  case Lock::ImmersiveOnly:
    return "Turn on Immersive Mode to change it.";
  case Lock::DisplayFixed:
    return "Choose Immersive Mode on the VR settings page first.";
  case Lock::AutosaveOff:
    return "Turn on Autosave to change it.";
  case Lock::SwitchedOff:
    return fmt::format("Turn on {} to change it.", row.label);
  case Lock::CannotCurve:
    return "This VR runtime cannot curve the screen.";
  case Lock::NoChromaKey:
    return "Choose Chroma Key as the Background to change it.";
  case Lock::SuperResolutionOff:
    return "Choose AMD CAS or SGSR 1 as Super Resolution to change it.";
  case Lock::FrameGenOff:
    return "Turn on Frame Generation to change it.";
  case Lock::BlackFrameInsertionOn:
    return "Turn off Black Frame Insertion to use it.";
  case Lock::AchievementsOff:
    return "Turn on Achievements to change it.";
  case Lock::PopUpsOff:
    return "Turn on Pop-Ups to change it.";
  case Lock::DepthOff:
    return "Turn up 3D Depth to change it.";
  case Lock::ConversionOff:
    return "Turn on 3D Conversion to change it.";
  case Lock::CannotFoveate:
    return "This VR runtime or GPU cannot foveate.";
  case Lock::None:
    break;
  }
  return {};
}

std::string ShaderLabel(std::string_view file)
{
  if (const BundledShader* const bundled = FindBundledShader(file))
    return bundled->label;
  std::string label(file);
  bool word_start = true;
  for (char& c : label)
  {
    if (c == '_')
      c = ' ';
    else if (word_start)
      c = Common::ToUpper(c);
    word_start = c == ' ';
  }
  return label;
}

std::vector<std::string> PickShaders(std::vector<std::string> own,
                                     const std::vector<std::string>& bundled,
                                     const std::vector<std::string>& in_use)
{
  std::ranges::sort(own);
  std::vector<std::string> shaders;
  const auto add = [&shaders](const std::string& name) {
    if (!name.empty() && !Common::Contains(shaders, name))
      shaders.push_back(name);
  };
  for (const std::string& name : own)
    add(name);
  for (const BundledShader& shader : BUNDLED_SHADERS)
  {
    if (Common::Contains(bundled, shader.file))
      add(shader.file);
  }
  // The ones in use stay in the list, in place of the last ones if it is full.
  std::vector<std::string> keep;
  for (const std::string& name : in_use)
  {
    if (!name.empty() && !Common::Contains(keep, name))
      keep.push_back(name);
  }
  const std::size_t room = MAX_SHADERS - std::min(keep.size(), MAX_SHADERS);
  std::vector<std::string> picked;
  std::size_t others = 0;
  for (const std::string& name : shaders)
  {
    if (Common::Contains(keep, name))
      picked.push_back(name);
    else if (others++ < room)
      picked.push_back(name);
  }
  for (const std::string& name : keep)
  {
    if (!Common::Contains(picked, name))
      picked.push_back(name);
  }
  shaders = std::move(picked);
  return shaders;
}

std::vector<SettingOption> GetOptions(const SettingRow& row, const SettingState& state)
{
  if (row.id == SettingId::Shader)
  {
    std::vector<SettingOption> options = row.options;
    for (std::size_t i = 0; i < state.values.shaders.size(); ++i)
    {
      const std::string& file = state.values.shaders[i];
      const BundledShader* const bundled = FindBundledShader(file);
      options.push_back({ShaderLabel(file), ToNumber(i + 1),
                         bundled ? bundled->tooltip : "Yours, from the Shaders folder."});
    }
    return options;
  }
  if (row.id == SettingId::Background && !state.can_passthrough)
  {
    std::vector<SettingOption> options = row.options;
    std::erase_if(options, [](const SettingOption& option) { return option.value == 1.0f; });
    return options;
  }
  // Only a Wii U game has a Secondary Screen.
  if (row.id == SettingId::MouseMode && !state.wiiu)
  {
    std::vector<SettingOption> options = row.options;
    options[0] = {"Off", 0.0f, "The mouse does nothing in the headset."};
    return options;
  }
  if (row.id != SettingId::AntiAliasing)
    return row.options;
  std::vector<SettingOption> options;
  for (const SettingOption& option : row.options)
  {
    if (option.value <= 1.0f ||
        Common::Contains(state.values.aa_modes, static_cast<u32>(option.value)))
    {
      options.push_back(option);
    }
  }
  return options;
}

int FindOption(const std::vector<SettingOption>& options, float value)
{
  const auto it = std::ranges::find(options, value, &SettingOption::value);
  return it != options.end() ? static_cast<int>(it - options.begin()) : -1;
}

float SliderFraction(const SettingRow& row, float value)
{
  if (!row.options.empty())
  {
    // The last one that is not over it.
    std::size_t at = 0;
    while (at + 1 < row.options.size() && row.options[at + 1].value <= value)
      ++at;
    return static_cast<float>(at) / static_cast<float>(row.options.size() - 1);
  }
  const float t = row.exponential ? std::log(std::max(value, row.minimum) / row.minimum) /
                                        std::log(row.maximum / row.minimum) :
                                    (value - row.minimum) / (row.maximum - row.minimum);
  return std::clamp(t, 0.0f, 1.0f);
}

float SliderValue(const SettingRow& row, float t)
{
  t = std::clamp(t, 0.0f, 1.0f);
  if (!row.options.empty())
  {
    const float at = std::round(t * static_cast<float>(row.options.size() - 1));
    return row.options[static_cast<std::size_t>(at)].value;
  }
  float value = row.minimum + t * (row.maximum - row.minimum);
  float step = row.step;
  if (row.exponential)
  {
    // Two digits are enough.
    value = row.minimum * std::pow(row.maximum / row.minimum, t);
    step = std::max(step, std::pow(10.0f, std::floor(std::log10(value)) - 1.0f));
  }
  return std::clamp(std::round(value / step) * step, row.minimum, row.maximum);
}

std::string FormatValue(const SettingRow& row, float value)
{
  if (row.format)
    return row.format(value);
  const int option = FindOption(row.options, value);
  if (option >= 0)
    return row.options[static_cast<std::size_t>(option)].label;
  // From the settings page or a config file.
  return row.id == SettingId::InternalResolution ? fmt::format("{:.0f}x", value) : "Other";
}

std::string FormatValue(const SettingRow& row, float value, const SettingState& state)
{
  if (!row.format)
  {
    const std::vector<SettingOption> options = GetOptions(row, state);
    const int option = FindOption(options, value);
    if (option >= 0)
      return options[static_cast<std::size_t>(option)].label;
  }
  return FormatValue(row, value);
}

float AspectRatioValue(AspectMode mode, int width, int height)
{
  if (mode == AspectMode::CustomStretch)
  {
    for (std::size_t i = 0; i < SCREEN_SHAPES.size(); ++i)
    {
      if (SCREEN_SHAPES[i].width == width && SCREEN_SHAPES[i].height == height)
        return FIRST_SHAPE + ToNumber(i);
    }
  }
  return ToNumber(mode);
}

std::optional<std::pair<int, int>> AspectRatioShape(float value)
{
  const long i = std::lround(value - FIRST_SHAPE);
  if (i < 0 || i >= static_cast<long>(SCREEN_SHAPES.size()))
    return std::nullopt;
  const ScreenShape& shape = SCREEN_SHAPES[static_cast<std::size_t>(i)];
  return std::pair{shape.width, shape.height};
}

const Config::Location& GetSettingLocation(SettingId id)
{
  return *std::ranges::find(GetBindings(), id, &Binding::id)->location;
}

SettingValues ReadSettings()
{
  SettingValues values;
  for (const Binding& binding : GetBindings())
  {
    values.game[Index(binding.id)] = binding.read();
    values.global[Index(binding.id)] = binding.read_base();
    values.game_value[Index(binding.id)] =
        GameSettingScope::HasGameValue(*binding.location, binding.store);
    values.own_value[Index(binding.id)] =
        GameSettingScope::HasOwnValue(*binding.location, binding.store);
  }
  values.aa_modes = g_backend_info.AAModes;
  values.shaders = ListShaders();
  const std::size_t shader = Index(SettingId::Shader);
  values.game[shader] = ShaderNumber(values.shaders, Config::Get(Config::GFX_ENHANCE_POST_SHADER));
  values.global[shader] =
      ShaderNumber(values.shaders, Config::GetBase(Config::GFX_ENHANCE_POST_SHADER));
  return values;
}

void WriteSetting(SettingId id, float value, SettingScope scope, bool save)
{
  std::ranges::find(GetBindings(), id, &Binding::id)->write(value, scope, save);
}

void UseGlobalValues(MenuSection section)
{
  for (const Binding& binding : GetBindings())
  {
    if (GetSettingRow(binding.id).section == section && binding.store != SettingStore::Global)
      binding.use_global();
  }
}
}  // namespace VR::UI
