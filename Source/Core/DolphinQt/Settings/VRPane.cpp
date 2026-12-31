// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "DolphinQt/Settings/VRPane.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <map>
#include <optional>

#include <QCheckBox>
#include <QDir>
#include <QFileInfo>
#include <QEvent>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include "Common/Config/Config.h"
#include "Core/AchievementManager.h"
#include "Core/Config/AchievementSettings.h"
#include "Core/Config/GraphicsSettings.h"
#include "Core/Config/MainSettings.h"
#include "Core/ConfigManager.h"
#include "Core/Core.h"
#include "Core/System.h"
#include "Core/WiiU/WiiUGameInfo.h"

#include "DolphinQt/Config/ConfigControls/ConfigInteger.h"
#include "DolphinQt/Config/HideObjectAddEditDialog.h"
#include "DolphinQt/Config/ToolTipControls/ToolTipComboBox.h"
#include "DolphinQt/Debugger/CullingCodeFinderWidget.h"
#include "DolphinQt/Debugger/ShaderHunterWidget.h"
#include "DolphinQt/Host.h"
#include "DolphinQt/QtUtils/DolphinFileDialog.h"
#include "DolphinQt/QtUtils/ModalMessageBox.h"
#include "DolphinQt/Settings.h"
#include "UICommon/GameCovers.h"
#include "VideoCommon/VR/FrameUI/GamesHost.h"
#include "VideoCommon/VR/FrameUI/Online.h"
#include "VideoCommon/VR/FrameUI/UnlockSounds.h"
#include "VideoCommon/HideObjectEngine.h"
#include "VideoCommon/ShaderHunter.h"
#include "VideoCommon/VideoConfig.h"
#ifdef ENABLE_VR
#include "VideoCommon/VR/FrameGen.h"
#include "VideoCommon/VR/FrameUI/MenuSettings.h"
#include "VideoCommon/VR/OpenXRManager.h"
#include "VideoCommon/VR/Perf/Optimize.h"
#endif

namespace
{
QString FormatMeters(float value)
{
  return QString::asprintf("%.1f m", value);
}

// The scale is exponential: small values need decimals to read meaningfully, large ones don't.
QString FormatWorldScale(float value)
{
  return QString::asprintf(value < 10.0f ? "%.2f" : (value < 100.0f ? "%.1f" : "%.0f"), value);
}

// As few decimals as it takes.
QString FormatPlain(float value)
{
  return QString::number(std::round(value * 100.0) / 100.0);
}

#ifdef ENABLE_VR
// The VR menu's tooltips of a row's choices (MenuSettings.cpp) on the list's items, which are in
// the same order (Tools/check-vr-menu.py).
void SetChoiceTips(QComboBox* box, VR::UI::SettingId id)
{
  const auto& options = VR::UI::GetSettingRow(id).options;
  for (int i = 0; i < box->count() && i < static_cast<int>(options.size()); ++i)
  {
    const std::string& tip = options[static_cast<std::size_t>(i)].tooltip;
    if (!tip.empty())
      box->setItemData(i, QString::fromStdString(tip), Qt::ToolTipRole);
  }
}
#endif
}  // namespace

// ---- VRSettingsPage ----------------------------------------------------------------------------

// Names that the VR menu in the headset also uses have to be the same here.
VRSettingsPage::Text VRSettingsPage::GetText(const Config::Location& location)
{
  static const std::map<Config::Location, Text> texts{
      // Off is Stereoscopic 3D. Flat, the game in the window, is a check box of its own
      // (AddDisplay).
      {Config::GFX_VR_PRESENTATION_MODE.GetLocation(),
       {tr("Immersive Mode"),
        tr("The game camera follows your head.")}},

      // Screen
      {Config::GFX_VR_VIRTUAL_SCREEN.GetLocation(),
       {tr("2D Parts on a Screen"),
        tr("Puts menus, videos and the HUD on a screen in front of you.")}},
      {Config::GFX_VR_SCREEN_DISTANCE.GetLocation(),
       {tr("Distance"), tr("How far away the screen is, or in Immersive the 2D parts' screen.")}},
      {Config::GFX_VR_SCREEN_SIZE.GetLocation(),
       {tr("Size"), tr("How tall the screen is, or in Immersive the 2D parts' screen.")}},
      {Config::GFX_VR_HUD_THICKNESS.GetLocation(),
       {tr("HUD Layer Separation"),
        tr("Spreads the HUD's layers apart in depth, leaving flat menus and videos flat.")}},
      {Config::GFX_VR_SUPER_RESOLUTION.GetLocation(),
       {tr("Super Resolution"), tr("Sharpens or upscales the game's picture.")}},
      {Config::GFX_VR_SUPER_RESOLUTION_SHARPNESS.GetLocation(),
       {tr("Sharpness"), tr("How strongly edges are sharpened.")}},
      {Config::GFX_VR_FRAME_GEN.GetLocation(),
       {tr("Frame Generation"),
        tr("Adds frames with Lossless Scaling Frame Generation (LSFG, Performance mode), from your "
           "own Lossless.dll.")}},
      {Config::GFX_VR_FRAME_GEN_FLOW.GetLocation(),
       {tr("Flow Scale"), tr("How finely LSFG tracks motion; lower uses less GPU.")}},
      {Config::GFX_VR_MOTION_CLARITY.GetLocation(),
       {tr("Black Frame Insertion"),
        tr("A black frame after each picture, for clearer motion at 120 Hz.")}},
      {Config::GFX_VR_SCREEN_DEPTH.GetLocation(), {tr("3D Depth"), tr("How strong the 3D is.")}},
      {Config::GFX_VR_3D_CONVERSION.GetLocation(),
       {tr("3D Conversion"), tr("Adds 3D to games that show both eyes the same picture.")}},
      {Config::GFX_VR_LAYER_SEPARATION.GetLocation(),
       {tr("Layer Separation"), tr("How far apart the layers are. 0 turns it off.")}},
      {Config::GFX_VR_SCREEN_HUD_DEPTH.GetLocation(),
       {tr("HUD Depth"), tr("How far in front of or behind the screen the HUD sits.")}},
      {Config::GFX_VR_WINDOW_PARALLAX.GetLocation(),
       {tr("Window Parallax"),
        tr("Moving your head sideways slides near things against far ones, like looking through a "
           "window.")}},
      {Config::GFX_STEREO_CONVERGENCE.GetLocation(),
       {tr("Convergence"), tr("The game distance that sits at the screen. Higher brings more of the world out of "
          "it.")}},
      {Config::GFX_VR_SCREEN_CURVE.GetLocation(),
       {tr("Screen Curve"), tr("Bends the screen so its sides come toward you.")}},
      {Config::GFX_VR_LOCK_SCREEN.GetLocation(),
       {tr("Lock Screen"), tr("Keeps the grips from moving the screen.")}},

      // The Wii U's two screens
      {Config::GFX_VR_SCREEN_LAYOUT.GetLocation(),
       {tr("Screen Layout"), tr("Where the Secondary Screen sits.")}},
      {Config::GFX_VR_SCREEN_GAP.GetLocation(),
       {tr("Screen Gap"), tr("How far apart the two screens are.")}},
      {Config::GFX_VR_SECONDARY_SCREEN_SIZE.GetLocation(),
       {tr("Secondary Screen Size"), tr("How large the Secondary Screen is.")}},
      {Config::GFX_VR_WRIST_SCREEN_SIZE.GetLocation(),
       {tr("Secondary Screen Size"), tr("How big it is on your wrist.")}},
      {Config::GFX_VR_WRIST_SCREEN_OPACITY.GetLocation(),
       {tr("Secondary Screen Opacity"), tr("Lower lets you see through it.")}},
      {Config::GFX_VR_WRIST_SCREEN_ANGLE.GetLocation(),
       {tr("Wrist Angle"), tr("0\u00b0 is the back of your wrist, 180\u00b0 the inside.")}},
      {Config::GFX_VR_WRIST_SCREEN_ARM.GetLocation(),
       {tr("Arm Position"), tr("Higher moves it toward your hand.")}},
      {Config::GFX_VR_MOTION_CONTROLS.GetLocation(),
       {tr("Motion Controls"),
        tr("The controller or headset that acts as the GamePad's gyroscope.")}},
      {Config::GFX_VR_TOUCHPAD_TOUCH.GetLocation(),
       {tr("Touchpad"), tr("How a gamepad's touchpad touches the Secondary Screen.")}},
      {Config::GFX_VR_TOUCHPAD_SIDE.GetLocation(),
       {tr("Touchpad Side"), tr("Which touchpad touches the Secondary Screen; with Both, the last "
                                "one you touched does.")}},
      {Config::GFX_VR_TOUCHPAD_TOUCH_LEFT.GetLocation(),
       {tr("Left Touchpad"), tr("How the left touchpad touches the Secondary Screen.")}},
      {Config::GFX_VR_POINTER_DOT.GetLocation(),
       {tr("Pointer Dot"), tr("The dot where a touchpad or the mouse points on the Secondary "
                              "Screen.")}},
      {Config::GFX_VR_TOUCHPAD_RECENTRE.GetLocation(),
       {tr("Touchpad Recentre at Edge"),
        tr("A drag that reaches the screen's edge lifts and goes on from the middle.")}},
      {Config::GFX_VR_MOUSE_RECENTRE.GetLocation(),
       {tr("Mouse Recentre at Edge"),
        tr("A drag that reaches the screen's edge lifts and goes on from the middle.")}},
      {Config::GFX_VR_MOUSE_MODE.GetLocation(),
       {tr("Mouse Mode"),
        tr("What the mouse does in the headset; hold both buttons for 3 seconds to switch.")}},
      {Config::GFX_VR_CURSOR_SPEED.GetLocation(),
       {tr("Cursor Speed"), tr("How far the mouse moves its cursor.")}},
      {Config::GFX_VR_DETACH_SCREENS.GetLocation(),
       {tr("Detach Screens"), tr("The Secondary Screen moves on its own.")}},
      {Config::GFX_VR_SWAP_SCREENS.GetLocation(),
       {tr("Swap Screens"), tr("The two screens trade pictures.")}},
      {Config::GFX_VR_HIDE_SECONDARY_SCREEN.GetLocation(),
       {tr("Hide Secondary Screen"), tr("Shows only the Primary Screen.")}},
      {Config::GFX_VR_GAZE_DIM_SECONDARY.GetLocation(),
       {tr("Gaze-Dim Secondary Screen"), tr("Dims the Secondary Screen until you look at it.")}},
      {Config::GFX_VR_GAZE_DIM_AMOUNT.GetLocation(),
       {tr("Dim Amount"),
        tr("How much the Secondary Screen dims while you're not looking at it.")}},

      // Immersive
      {Config::GFX_VR_UNITS_PER_METER.GetLocation(),
       {tr("World Scale"), tr("How big the game world feels: higher makes it smaller.")}},
      {Config::GFX_VR_STEREO_SEPARATION.GetLocation(),
       {tr("3D Depth"), tr("How strong the 3D is.")}},
      {Config::GFX_VR_ENABLE_LEAN_BACK_ANGLE.GetLocation(),
       {tr("Lean Back"), tr("Tilts the camera, for games with a tilted view.")}},
      {Config::GFX_VR_LEAN_BACK_ANGLE.GetLocation(),
       {tr("Lean Back"), tr("Above 0 leans back, below 0 leans forward.")}},
      {Config::GFX_VR_ENABLE_CAMERA_FORWARD.GetLocation(),
       {tr("Camera Forward"), tr("Moves the camera forward or back.")}},
      {Config::GFX_VR_CAMERA_FORWARD.GetLocation(),
       {tr("Camera Forward"), tr("Above 0 is forward, below 0 is back.")}},
      {Config::GFX_VR_ENABLE_CAMERA_HEIGHT.GetLocation(),
       {tr("Camera Height"), tr("Moves the camera up or down.")}},
      {Config::GFX_VR_CAMERA_HEIGHT.GetLocation(),
       {tr("Camera Height"), tr("Above 0 is up, below 0 is down.")}},
      {Config::GFX_VR_ENABLE_CAMERA_ANCHOR.GetLocation(),
       {tr("Camera Anchor"),
        tr("Puts the camera on something in the game, for example a character's head. Only in "
           "games with an anchor set up.")}},
      {Config::GFX_VR_CAMERA_ANCHOR_SMOOTHING.GetLocation(),
       {tr("Anchor Smoothing"),
        tr("How softly the camera follows its anchor. 0 follows every movement.")}},
      {Config::GFX_VR_ENABLE_CONTROLLER_ANCHOR.GetLocation(),
       {tr("Controller Anchor"),
        tr("Puts things from the game in your hands, for example a sword. Only in games with an "
           "anchor set up.")}},
      {Config::GFX_VR_REMOVE_BARS.GetLocation(),
       {tr("Remove Cinematic Bars"), tr("Removes the black bars at the top and bottom.")}},

      // Headset
      {Config::GFX_VR_REQUESTED_REFRESH_RATE.GetLocation(),
       {tr("Refresh Rate"),
        tr("The headset's refresh rate, smoothest at a multiple of the game's frame rate. Applies "
           "from the next game.")}},
      {Config::GFX_VR_RESOLUTION_SCALE.GetLocation(),
       {tr("Resolution Scale"),
        tr("Resolution of the picture in the headset. Higher is sharper and slower. Applies from "
           "the next game.")}},
      {Config::GFX_VR_EAGER_HEARTBEAT.GetLocation(),
       {tr("Frame Pacing"), tr("How often a picture is shown.")}},
      {Config::GFX_VR_PASSTHROUGH.GetLocation(),
       {tr("Passthrough"), tr("Shows your room around the game, if the headset can.")}},
      {Config::GFX_VR_BACKGROUND.GetLocation(),
       {tr("Background"), tr("What shows behind the screen.")}},
      {Config::GFX_VR_CHROMA_KEY_COLOR.GetLocation(),
       {tr("Key Colour"), tr("The colour Virtual Desktop or OBS removes to show your room.")}},
      {Config::GFX_VR_GAMMA.GetLocation(),
       {tr("Gamma"), tr("Darkens a picture that is too bright.")}},
      {Config::GFX_VR_FOVEATION_LEVEL.GetLocation(),
       {tr("Foveated Rendering"), tr("Lowers resolution outside where you look to save GPU time. "
                                     "Applies from the next game.")}},
      {Config::GFX_VR_FOVEATION_DYNAMIC.GetLocation(),
       {tr("Dynamic Foveation"), tr("Less detail only when the headset is busy.")}},

      // Menu and Pointers
      {Config::MAIN_INTERFACE_WINDOW_SCALE.GetLocation(),
       {tr("Window Scale"),
        tr("The size of text and buttons in Boto VR's window. Applies from the next start.")}},
      {Config::GFX_VR_POINTER_BEAMS.GetLocation(),
       {tr("Pointer Beams"),
        tr("Shows where the controllers point during a game, not only in the menu.")}},
      {Config::GFX_VR_TOASTS.GetLocation(),
       {tr("Messages"), tr("Shows short messages, for example Quick Saved.")}},
      {Config::MAIN_FAST_FORWARD_SPEED.GetLocation(),
       {tr("Fast Forward Speed"), tr("How fast Fast Forward runs the game.")}},
      {Config::GFX_VR_MENU_PAUSES_GAME.GetLocation(),
       {tr("Menu Pauses Game"), tr("Pauses the game while this menu is open.")}},
      {Config::GFX_VR_CONTROLLERS.GetLocation(),
       {tr("Controllers"), tr("Which controllers the controls, pictures and buttons are for. Automatic uses the ones "
          "SteamVR reports.")}},
      {Config::GFX_VR_L3_SWITCHES_DISPLAY.GetLocation(),
       {tr("L3 Switches Immersive Mode"),
        tr("Holding L3 for 1 second turns Immersive Mode on or off.")}},
      {Config::GFX_VR_MENU_SOUNDS.GetLocation(),
       {tr("Menu Sounds"),
        tr("Plays a sound when you point at, switch or toggle a menu control.")}},
      {Config::GFX_VR_SHOW_STATS.GetLocation(),
       {tr("Show Stats"), tr("Shows the stats while you play.")}},
      {Config::GFX_VR_STATS_POSITION.GetLocation(),
       {tr("Stats Position"), tr("Where the stats show: in front of you, or on your left wrist.")}},

#ifdef USE_RETRO_ACHIEVEMENTS
      // Online
      {Config::RA_ENABLED.GetLocation(),
       {tr("Achievements"), tr("Earns achievements in games with your RetroAchievements account.")}},
      {Config::RA_HARDCORE_ENABLED.GetLocation(),
       {tr("Hardcore Mode"),
        tr("Turns off save states, cheats, VR patches and switching between VR and Flat.")}},
      {Config::RA_POPUPS_ENABLED.GetLocation(),
       {tr("Pop-Ups"), tr("Shows a pop-up when you unlock an achievement.")}},
      {Config::RA_POPUP_POSITION.GetLocation(),
       {tr("Pop-Up Position"), tr("Where the pop-ups show.")}},
      {Config::RA_UNLOCK_SOUND_GAMECUBE.GetLocation(),
       {tr("GameCube Unlock Sound"), tr("Plays when you unlock an achievement.")}},
      {Config::RA_UNLOCK_SOUND_WII.GetLocation(),
       {tr("Wii Unlock Sound"), tr("Plays when you unlock an achievement.")}},
      {Config::RA_PROGRESS_ENABLED.GetLocation(),
       {tr("Progress"), tr("Shows a bar when you get closer to an achievement.")}},
      {Config::RA_CHALLENGE_INDICATORS_ENABLED.GetLocation(),
       {tr("Challenges"), tr("Shows a challenge's badge for a few seconds when it starts.")}},
      {Config::RA_LEADERBOARD_TRACKER_ENABLED.GetLocation(),
       {tr("Leaderboard Attempts"), tr("Shows your time or score during a leaderboard attempt.")}},
#endif

      // Autosave
      {Config::MAIN_AUTOSAVE_ENABLED.GetLocation(),
       {tr("Autosave"), tr("Saves on its own as you play and when the game closes.")}},
      {Config::MAIN_AUTOSAVE_MINUTES.GetLocation(),
       {tr("Every"), tr("Minutes of play between autosaves.")}},
      {Config::MAIN_AUTOSAVE_KEEP.GetLocation(),
       {tr("Keep"), tr("How many autosaves the game keeps. The oldest go.")}},

      // Fast Forward
      {Config::MAIN_FAST_FORWARD_AUDIO.GetLocation(),
       {tr("Fast Forward Audio"), tr("How the sound plays while fast forwarding.")}},

      // Advanced
      {Config::GFX_VR_REFERENCE_SPACE_MODE.GetLocation(),
       {tr("Starting Position"),
        tr("Where you are when a game starts: your own position, the middle of the play area at "
           "your height, or the middle of the play area. Applies from the next game.")}},
      {Config::GFX_VR_TRACKING_MODE.GetLocation(),
       {tr("Head Tracking"), tr("Which head movements move the camera.")}},
      {Config::GFX_VR_FORCED_VBI_FREQUENCY.GetLocation(),
       {tr("Force Game Refresh"),
        tr("Runs the game at this refresh rate. Many games then play too fast. Headset Rate is "
           "the closest rate in the list.")}},
      {Config::GFX_VR_USE_VULKAN_MULTIVIEW.GetLocation(),
       {tr("Draw Both Eyes at Once"), tr("Faster. Turn it off if one eye looks wrong. Applies "
                                         "from the next game.")}},
      {Config::GFX_VR_EFB_FOVEATION.GetLocation(),
       {tr("Foveate the Game's Own Picture"),
        tr("Also foveates the game's own picture, faster in some games and slower in others.")}},
      {Config::GFX_VR_SMART_EFB_FOVEATION.GetLocation(),
       {tr("Smart Foveated EFB"),
        tr("Foveates only the parts of the game's picture that get faster with it.")}},
      {Config::GFX_VR_FOVEATION_INNER_RING.GetLocation(),
       {tr("Inner Ring Size"), tr("Full resolution area around where you look.")}},
      {Config::GFX_VR_FOVEATION_MIDDLE_RING.GetLocation(),
       {tr("Middle Ring Size"),
        tr("Outer edge of the middle ring. Everything beyond uses the outer resolution.")}},
      {Config::GFX_VR_FOVEATION_MIDDLE_RATE.GetLocation(),
       {tr("Middle Ring Resolution"),
        tr("Detail in the middle ring. Lower fractions save more GPU time.")}},
      {Config::GFX_VR_FOVEATION_OUTER_RATE.GetLocation(),
       {tr("Outer Ring Resolution"),
        tr("Detail past the middle ring. Lower fractions save more GPU time.")}},
      {Config::GFX_VULKAN_RECORDING_WORKER.GetLocation(),
       {tr("Vulkan Recording Worker"),
        tr("Records Vulkan draws on a helper thread to take work off the video thread. For the "
           "next game start.")}},
      // Performance
      {Config::GFX_VR_DYNAMIC_RESOLUTION.GetLocation(),
       {tr("Dynamic Resolution"),
        tr("Raises or lowers the resolution to suit how busy the GPU is.")}},
      {Config::GFX_VR_PIN_EMULATION_CORES.GetLocation(),
       {tr("Pin Emulation Threads"),
        tr("Keeps the main emulation threads on the fastest CPU cores. For the next game "
           "start.")}},
      {Config::GFX_VR_PERFORMANCE_HINT.GetLocation(),
       {tr("Performance Hint"),
        tr("Asks the VR runtime for high CPU and GPU speed, if it offers that. For the next game "
           "start.")}},
      {Config::GFX_VR_ASYNC_EFB_COPIES.GetLocation(),
       {tr("Non-Blocking EFB Copies"),
        tr("Does not wait for the GPU when the game copies the picture to memory.")}},
      {Config::GFX_VR_NON_BLOCKING_PERF_QUERIES.GetLocation(),
       {tr("Non-Blocking Perf Queries"),
        tr("Does not wait for the GPU to answer the game's questions about what was drawn.")}},
      {Config::GFX_VR_SKIP_OVERWRITTEN_CLEARS.GetLocation(),
       {tr("Skip Overwritten Clears"),
        tr("Leaves out clears of the picture that are drawn over anyway. Immersive only.")}},
      {Config::GFX_VR_SPLIT_GPU_WORK.GetLocation(),
       {tr("Split GPU Work"),
        tr("At 3x and above, sends each frame to the GPU in parts, for a headset that "
           "freezes at a high Internal Resolution.")}},
      {Config::GFX_VR_PERF_LOG.GetLocation(),
       {tr("Performance Log"), tr("Writes a line a second to perf.csv in the Logs folder.")}},

#ifndef BOTOVR_STEAMVR
      {Config::GFX_VR_MIRROR_VIEW.GetLocation(),
       {tr("Desktop Mirror View"), tr("What the window on the desktop shows.")}},
#endif

      {Config::GFX_VR_EXACT_SCREEN_DEPTH.GetLocation(),
       {tr("Exact 2D Depth"), tr("Draws 2D parts in the game's own order. For menus that flicker "
                                 "or a map that is missing.")}},
      {Config::GFX_VR_AUTO_NATIVE_EFB_EFFECTS.GetLocation(),
       {tr("Full-View Effects"),
        tr("Blur, bloom and such fill the view and not the 2D screen. Turn it off if a 2D part "
           "leaves the screen.")}},
      {Config::GFX_VR_PANES_ON_SCREEN.GetLocation(),
       {tr("Small 3D Models on the Screen"),
        tr("Keeps 3D models in menus on the 2D screen, so that they do not sway with your "
           "head.")}},
      {Config::GFX_VR_HEAD_LOCKED_CURVATURE.GetLocation(),
       {tr("Head-Locked Curve"), tr("Curves the parts that are set to follow your head.")}},
      {Config::GFX_VR_CLEAR_EFB_COPIES.GetLocation(),
       {tr("Remove Wide Effects"),
        tr("Removes effects that are at least this wide, for example bloom. The whole picture "
           "is 640 wide, so use 400 to 640.")}},
      {Config::GFX_VR_DONT_CLEAR_SCREEN.GetLocation(),
       {tr("Don't Clear Screen"), tr("Keeps the last picture where the game draws nothing. For "
                                     "games that flicker.")}},
      {Config::GFX_VR_DISABLE_CPU_CULL.GetLocation(),
       {tr("Show Missing Objects"),
        tr("Draws objects that are otherwise left out. A little slower.")}},
      {Config::GFX_VR_HEAD_CPU_CULL.GetLocation(),
       {tr("Head-Cone CPU Culling"),
        tr("Leaves out what is outside your headset's view, so there is less to draw.")}},
      {Config::GFX_VR_SCREEN_WHILE_ZOOMED.GetLocation(),
       {tr("Screen While Zoomed"),
        tr("Shows the game on a screen while it zooms in, as through a scope.")}},
      {Config::GFX_VR_DOLPHINXR_RENDER_FIXES.GetLocation(),
       {tr("dolphinXR Rendering Fixes"),
        tr("dolphinXR's fixes for games drawn upside down, with far depth, a moved scene or "
           "picture copies.")}},
      {Config::GFX_VR_WIIMOTE_MOTION_MODEL.GetLocation(),
       {tr("dolphinXR Wii Remote Motion"),
        tr("The VR controllers' Wii Remote motion and pointer from dolphinXR.")}},
      {Config::GFX_VR_WIIMOTE_MOTION_PITCH.GetLocation(),
       {tr("Wii Remote Pitch"), tr("How far the controller's Wii Remote is tilted.")}},
      {Config::GFX_VR_FRAME_SIZE_FROM_XFB.GetLocation(),
       {tr("Match Shown Picture Size"),
        tr("Takes the size of the picture from what the game shows. Fixes Metroid Prime Trilogy "
           "and Mario Golf.")}},
      {Config::GFX_VR_DETECT_RENDER_TARGETS.GetLocation(),
       {tr("Steady Shadows and Reflections"),
        tr("Keeps shadows and reflections from moving with your head. Experimental.")}},
      {Config::GFX_VR_ORTHO_SCISSOR_FIX.GetLocation(),
       {tr("Fix Cut-Off 2D Parts"), tr("Shows all of 2D parts that are cut off, for example the "
                                       "item roulette in Mario Kart: Double Dash!!.")}},
      {Config::GFX_VR_DETECT_SKYBOX.GetLocation(),
       {tr("Distant Sky"), tr("Puts a sky that is too close far away.")}},
      {Config::GFX_VR_SKIP_BACKGROUND_FILL.GetLocation(),
       {tr("Skip Background Fill"), tr("Leaves out flat full-screen fills behind the scene.")}},
      {Config::GFX_VR_PER_EYE_SCREEN_COPIES.GetLocation(),
       {tr("Screen Copies Follow Each Eye"),
        tr("Moves small distorted screen-copy effects (like Metroid Prime charged shots) to "
           "match each eye.")}},
      {Config::GFX_VR_METROID_THERMAL_VISOR_FIX.GetLocation(),
       {tr("Metroid Prime Thermal Visor Fix"), tr("Shows the thermal visor in 3D in both eyes.")}},

      {Config::GFX_VR_PASSTHROUGH_REMOVE_BLACK_BG.GetLocation(),
       {tr("Show Room in Empty Areas"), tr("Shows the room where the game draws nothing.")}},
      {Config::GFX_VR_PASSTHROUGH_REMOVE_BLACK_CLEARS.GetLocation(),
       {tr("Show Room in Black Areas"),
        tr("Shows the room where the game leaves the picture black.")}},
      {Config::GFX_VR_PASSTHROUGH_SCENE_OPACITY.GetLocation(),
       {tr("Game Opacity"), tr("Lower shows the room through the game.")}},
      {Config::GFX_VR_PASSTHROUGH_COVERAGE_MODE.GetLocation(),
       {tr("Passthrough Quality"), tr("Exact keeps all effects of the game. Fast is faster.")}},

      {Config::GFX_VR_LOAD_CUSTOM_SHADERS.GetLocation(),
       {tr("Custom Shaders"), tr("Loads shaders from Load/Shaders and the game's ID.")}},
  };

  const auto it = texts.find(location);
  return it != texts.end() ? it->second : Text{};
}

QLabel* VRSettingsPage::MakeLabel(const Config::Location& location)
{
  return new QLabel(GetText(location).label + QLatin1Char(':'));
}

#ifdef ENABLE_VR
namespace
{
// Import Lossless.dll: the player picks the file; the dialog opens where Steam has it.
void ImportLossless(QWidget* parent)
{
  QString folder = QDir::homePath();
  const char* home = std::getenv("HOME");
  for (const std::string& path :
       VR::FrameGen::CandidatePaths({}, home ? home : "", {},
                                    VR::FrameGen::SteamLibraries(home ? home : "")))
  {
    const QFileInfo file(QString::fromStdString(path));
    if (file.exists())
    {
      folder = file.absolutePath();
      break;
    }
  }
  const QString chosen = DolphinFileDialog::getOpenFileName(
      parent, QObject::tr("Import Lossless.dll"), folder,
      QObject::tr("Lossless.dll (Lossless.dll);;DLL (*.dll)"));
  if (chosen.isEmpty())
    return;
  const VR::FrameGen::Import result = VR::FrameGen::ImportDll(chosen.toStdString());
  ModalMessageBox::information(parent, QObject::tr("Import Lossless.dll"),
                               QObject::tr(VR::FrameGen::ImportMessage(result)));
}
}  // namespace
#endif

VRSettingsPage::VRSettingsPage(QWidget* parent, QBoxLayout* layout, Config::Layer* layer,
                               Config::Layer* global_layer)
    : QObject(parent), m_layout(layout), m_layer(layer), m_global_layer(global_layer),
      m_headset_display(OpenXRPresentationMode::StereoScreen)
{
}

bool VRSettingsPage::eventFilter(QObject* object, QEvent* event)
{
  // The page is long: scrolling it must not change what happens to be under the pointer.
  if (event->type() == QEvent::Wheel && !static_cast<QWidget*>(object)->hasFocus())
  {
    event->ignore();
    return true;
  }
  return QObject::eventFilter(object, event);
}

void VRSettingsPage::ShowOnlyIn(unsigned displays, QWidget* widget)
{
  if (displays != ALL)
    m_widgets.emplace_back(displays, widget);
}

QGridLayout* VRSettingsPage::AddGroup(const QString& title, unsigned displays, QBoxLayout* layout)
{
  auto* const group = new QGroupBox(title);
  (layout ? layout : m_layout)->addWidget(group);
  ShowOnlyIn(displays, group);

  auto* const grid = new QGridLayout(group);
  grid->setColumnStretch(1, 1);
  return grid;
}

void VRSettingsPage::AddRow(QGridLayout* layout, unsigned displays, QWidget* label,
                            QWidget* control, QWidget* value)
{
  const int row = layout->rowCount();
  if (label)
  {
    layout->addWidget(label, row, 0);
    ShowOnlyIn(displays, label);
  }
  layout->addWidget(control, row, label ? 1 : 0, 1, (label ? 2 : 3) - (value ? 1 : 0));
  ShowOnlyIn(displays, control);
  if (value)
  {
    layout->addWidget(value, row, 2);
    ShowOnlyIn(displays, value);
  }
}

// RT64 draws an N64 game and Cemu a Wii U one: these are for the GameCube's graphics, the VR game patches and the Wii
// Remote (as MenuSettings.cpp has them for the VR menu).
unsigned VRSettingsPage::LeaveOut(unsigned displays, const Config::Location& location) const
{
  if (m_console == Console::GameCubeAndWii)
    return displays;
  const std::array<const Config::Location*, 12> gamecube{
      &Config::GFX_VR_LAYER_SEPARATION.GetLocation(),
      &Config::GFX_VR_VIRTUAL_SCREEN.GetLocation(),
      &Config::GFX_VR_SCREEN_HUD_DEPTH.GetLocation(),
      &Config::GFX_VR_WINDOW_PARALLAX.GetLocation(),
      &Config::GFX_VR_HUD_THICKNESS.GetLocation(),
      &Config::GFX_VR_ENABLE_CAMERA_ANCHOR.GetLocation(),
      &Config::GFX_VR_CAMERA_ANCHOR_SMOOTHING.GetLocation(),
      &Config::GFX_VR_ENABLE_CONTROLLER_ANCHOR.GetLocation(),
      &Config::GFX_VR_REMOVE_BARS.GetLocation(),
      &Config::GFX_VR_SCREEN_WHILE_ZOOMED.GetLocation(),
      &Config::GFX_VR_WIIMOTE_MOTION_MODEL.GetLocation(),
      &Config::GFX_VR_WIIMOTE_MOTION_PITCH.GetLocation(),
  };
  const auto is_location = [&location](const Config::Location* other) { return *other == location; };
  if (std::ranges::any_of(gamecube, is_location))
    return 0;
  const std::array<const Config::Location*, 5> foveation{
      &Config::GFX_VR_FOVEATION_LEVEL.GetLocation(),
      &Config::GFX_VR_FOVEATION_INNER_RING.GetLocation(),
      &Config::GFX_VR_FOVEATION_MIDDLE_RING.GetLocation(),
      &Config::GFX_VR_FOVEATION_MIDDLE_RATE.GetLocation(),
      &Config::GFX_VR_FOVEATION_OUTER_RATE.GetLocation(),
  };
  // Theirs is on the screen.
  if (m_console == Console::WiiU && std::ranges::any_of(foveation, is_location))
    return HEADSET;
  return displays;
}

ConfigBool* VRSettingsPage::AddBool(QGridLayout* layout, unsigned displays,
                                    const Config::Info<bool>& setting)
{
  displays = LeaveOut(displays, setting.GetLocation());
  auto* const check = Prepare(new ConfigBool(GetText(setting.GetLocation()).label, setting, m_layer,
                                             false, m_global_layer));
  AddRow(layout, displays, nullptr, check);
  return check;
}

ConfigFloatSlider* VRSettingsPage::AddSlider(QGridLayout* layout, unsigned displays,
                                             const Config::Info<float>& setting, float minimum,
                                             float maximum, float step,
                                             std::function<QString(float)> format,
                                             const Config::Info<bool>* enable,
                                             ConfigFloatSlider::ScaleMode scale)
{
  displays = LeaveOut(displays, setting.GetLocation());
  auto* const slider = Prepare(
      new ConfigFloatSlider(minimum, maximum, setting, step, m_layer, scale, m_global_layer));

  auto* const value = new QLabel;
  // So that the slider does not change its length with its value.
  value->setMinimumWidth(value->fontMetrics().horizontalAdvance(QStringLiteral("000.00 m")));
  const auto update = [slider, value, format = std::move(format)] {
    value->setText(format(slider->GetValue()));
  };
  update();
  connect(slider, &ConfigFloatSlider::valueChanged, slider, update);

  QWidget* label;
  if (enable)
  {
    label = Prepare(new ConfigBool(GetText(enable->GetLocation()).label, *enable, m_layer, false,
                                   m_global_layer));
  }
  else
  {
    label = new ConfigFloatLabel(GetText(setting.GetLocation()).label + QLatin1Char(':'), slider);
  }
  AddRow(layout, displays, label, slider, value);
  return slider;
}

// No Display row (as the VR menu): Flat, the game in the window, is this check box; in the headset
// Immersive Mode (AddImmersive) is Immersive or, off, Stereoscopic 3D. Both are
// GFX_VR_PRESENTATION_MODE.
void VRSettingsPage::AddDisplay()
{
  m_flat = new QCheckBox(tr("Flat"));
  m_flat->setToolTip(tr("Shows the game in the window, without the headset."));
  m_flat->setFocusPolicy(Qt::StrongFocus);
  if (m_global_layer && m_global_layer->Exists(Config::GFX_VR_PRESENTATION_MODE.GetLocation()))
  {
    QFont font = m_flat->font();
    font.setItalic(true);
    m_flat->setFont(font);
  }
  connect(m_flat, &QCheckBox::toggled, this, &VRSettingsPage::OnFlatToggled);
  m_layout->addWidget(m_flat);
}

void VRSettingsPage::OnFlatToggled(bool flat)
{
  // Back from Flat: the headset's display it had on this page, or Stereoscopic 3D.
  const OpenXRPresentationMode mode = flat ? OpenXRPresentationMode::Vulkan : m_headset_display;
  if (m_layer)
  {
    m_layer->Set(Config::GFX_VR_PRESENTATION_MODE, mode);
    Config::OnConfigChanged();
  }
  else
  {
    Config::SetBaseOrCurrent(Config::GFX_VR_PRESENTATION_MODE, mode);
  }
  OnDisplayChosen();
}

void VRSettingsPage::OnDisplayChosen()
{
  const OpenXRPresentationMode mode = Read(Config::GFX_VR_PRESENTATION_MODE);
  if (mode != OpenXRPresentationMode::Legacy)
  {
    const auto set = [this](const Config::Info<bool>& setting, bool value) {
      if (m_layer)
        m_layer->Set(setting, value);
      else
        Config::SetBaseOrCurrent(setting, value);
    };
    Config::ConfigChangeCallbackGuard guard;
    set(Config::GFX_VR_ENABLE_OPENXR, mode != OpenXRPresentationMode::Vulkan);
    set(Config::GFX_VR_FLAT_SCREEN, false);
    set(Config::GFX_VR_STEREO_SCREEN, mode == OpenXRPresentationMode::StereoScreen);
  }
  UpdateDisplay();
}

// As VideoConfig::Refresh resolves it.
VRSettingsPage::Display VRSettingsPage::GetDisplay() const
{
  const Display display = GetChosenDisplay();
  // VideoConfig: a Wii U game in the headset is always on the screen.
  return m_console == Console::WiiU && display != Flat ? Screen3D : display;
}

VRSettingsPage::Display VRSettingsPage::GetChosenDisplay() const
{
  switch (Read(Config::GFX_VR_PRESENTATION_MODE))
  {
  case OpenXRPresentationMode::Vulkan:
    return Flat;
  case OpenXRPresentationMode::Immersive:
    return Immersive;
  case OpenXRPresentationMode::StereoScreen:
    return Screen3D;
  case OpenXRPresentationMode::Legacy:
    break;
  }

  if (!Read(Config::GFX_VR_ENABLE_OPENXR))
    return Flat;
  if (Read(Config::GFX_VR_FLAT_SCREEN))
    return Screen2D;
  return Read(Config::GFX_VR_STEREO_SCREEN) ? Screen3D : Immersive;
}

void VRSettingsPage::UpdateDisplay()
{
  const Display display = GetDisplay();

  // An old config can hold OpenXRPresentationMode::Legacy, which is not a choice here. Immersive
  // Mode shows the display it gives, and only a choice replaces it.
  int index = -1;
  if (const Display chosen = GetChosenDisplay(); chosen == Screen3D)
    index = 0;
  else if (chosen == Immersive)
    index = 1;
  if (index >= 0)
  {
    m_headset_display =
        index == 1 ? OpenXRPresentationMode::Immersive : OpenXRPresentationMode::StereoScreen;
  }
  if (m_immersive_mode)
  {
    const QSignalBlocker blocker(m_immersive_mode);
    m_immersive_mode->setCurrentIndex(index);
  }
  if (m_flat)
  {
    const QSignalBlocker blocker(m_flat);
    m_flat->setChecked(display == Flat);
  }

  for (const auto& [displays, widget] : m_widgets)
    widget->setVisible((displays & display) != 0);
  const bool wrist = display != Flat && Read(Config::GFX_VR_SCREEN_LAYOUT) == 2;
  for (const auto& [for_wrist, widget] : m_for_wrist)
  {
    if (for_wrist != wrist)
      widget->setVisible(false);
  }

  // 3D Depth Off is plain 2D: the rows of the rest of Stereoscopic 3D do nothing (as the VR menu).
  const bool depth_on = !Config::IsVRScreenDepthOff(Read(Config::GFX_VR_SCREEN_DEPTH));
  for (QWidget* const widget : m_needs_depth)
    widget->setEnabled(depth_on);
}

void VRSettingsPage::NeedsDepth(QGridLayout* layout, QWidget* control)
{
  const int at = layout->indexOf(control);
  if (at < 0)
    return;
  int row, column, rows, columns;
  layout->getItemPosition(at, &row, &column, &rows, &columns);
  for (int c = 0; c < layout->columnCount(); ++c)
  {
    QLayoutItem* const item = layout->itemAtPosition(row, c);
    QWidget* const widget = item ? item->widget() : nullptr;
    if (widget && std::find(m_needs_depth.begin(), m_needs_depth.end(), widget) ==
                      m_needs_depth.end())
    {
      m_needs_depth.push_back(widget);
    }
  }
}

void VRSettingsPage::Finish()
{
  m_layout->addStretch();

  // After the controls' own handlers, as Immersive Mode's index is one of the things updated.
  connect(&Settings::Instance(), &Settings::ConfigChanged, this, &VRSettingsPage::UpdateDisplay);
  UpdateDisplay();
}

QGridLayout* VRSettingsPage::AddScreen()
{
  auto* const layout = AddGroup(tr("Screen"), HEADSET);

  // In Immersive, the screen is the one for the game's 2D parts.
  AddBool(layout, Immersive, Config::GFX_VR_VIRTUAL_SCREEN);
  AddSlider(layout, HEADSET, Config::GFX_VR_SCREEN_DISTANCE, Config::GFX_VR_SCREEN_DISTANCE_MIN,
            Config::GFX_VR_SCREEN_DISTANCE_MAX, Config::GFX_VR_SCREEN_DISTANCE_STEP, FormatMeters);
  AddSlider(layout, HEADSET, Config::GFX_VR_SCREEN_SIZE, Config::GFX_VR_SCREEN_SIZE_MIN,
            Config::GFX_VR_SCREEN_SIZE_MAX, Config::GFX_VR_SCREEN_SIZE_STEP, FormatMeters);
  AddChoice<int>(layout, Screen3D, Config::GFX_VR_SCREEN_CURVE,
                 {{tr("Off"), 0},
                  {tr("15°"), 15},
                  {tr("30°"), 30},
                  {tr("45°"), 45},
                  {tr("60°"), 60},
                  {tr("75°"), 75},
                  {tr("90°"), 90}});
  // Per game too, as in the VR menu. 0 is Off, plain 2D, and greys out the 3D rows (NeedsDepth).
  AddSlider(layout, Screen3D, Config::GFX_VR_SCREEN_DEPTH, 0.0f, 100.0f, 5.0f, [](float value) {
    if (Config::IsVRScreenDepthOff(value))
      return tr("Off");
    return value > 99.5f ? tr("Natural") : QString::asprintf("%.0f%%", value);
  });
  NeedsDepth(layout, AddSlider(layout, Screen3D, Config::GFX_VR_LAYER_SEPARATION, 0.0f,
                               Config::GFX_VR_LAYER_SEPARATION_MAX, 1.0f,
                               [](float value) { return QString::asprintf("%.0f", value); }));
  NeedsDepth(layout, AddSlider(layout, Screen3D, Config::GFX_VR_SCREEN_HUD_DEPTH,
                               Config::GFX_VR_SCREEN_HUD_DEPTH_MIN,
                               Config::GFX_VR_SCREEN_HUD_DEPTH_MAX,
                               Config::GFX_VR_SCREEN_HUD_DEPTH_STEP, [](float value) {
                                 return std::abs(value) < 0.5f ? tr("Off") :
                                                                 QString::asprintf("%+.0f", value);
                               }));
  NeedsDepth(layout, AddBool(layout, Screen3D, Config::GFX_VR_WINDOW_PARALLAX));
  AddSlider(layout, Immersive, Config::GFX_VR_HUD_THICKNESS, Config::GFX_VR_HUD_THICKNESS_MIN,
            Config::GFX_VR_HUD_THICKNESS_MAX, Config::GFX_VR_HUD_THICKNESS_STEP, [](float value) {
              return value <= 0.001f ? tr("Off") : QString::asprintf("%.2f m", value);
            });
  return layout;
}

void VRSettingsPage::AddWiiUScreens()
{
  auto* const layout = AddGroup(tr("Wii U Screens"), ALL);

  AddChoice<VR3DConversion>(layout, ALL, Config::GFX_VR_3D_CONVERSION,
                            {{tr("Off"), VR3DConversion::Off},
                             {tr("Z-Buffer 3D"), VR3DConversion::ZBuffer},
                             {tr("Geometry 3D"), VR3DConversion::Geometry}});
  AddChoice<int>(layout, ALL, Config::GFX_VR_SCREEN_LAYOUT,
                 {{tr("Stacked"), 0}, {tr("Side by Side"), 1}, {tr("Wrist"), 2}});
  const auto add_number = [this, layout](const Config::Info<int>& setting, int minimum, int maximum,
                                         int step, const QString& unit,
                                         std::optional<bool> for_wrist, unsigned displays = ALL) {
    auto* const number = Prepare(new ConfigInteger(minimum, maximum, setting, m_layer, step));
    number->setSuffix(unit);
    QLabel* const label = MakeLabel(setting.GetLocation());
    AddRow(layout, displays, label, number);
    if (for_wrist)
    {
      m_for_wrist.emplace_back(*for_wrist, label);
      m_for_wrist.emplace_back(*for_wrist, number);
    }
  };
  add_number(Config::GFX_VR_SCREEN_GAP, 0, Config::GFX_VR_SCREEN_GAP_MAX, 1, QStringLiteral("°"),
             false);
  add_number(Config::GFX_VR_SECONDARY_SCREEN_SIZE, Config::GFX_VR_SECONDARY_SCREEN_SIZE_MIN,
             Config::GFX_VR_SECONDARY_SCREEN_SIZE_MAX, 5, QStringLiteral("%"), false);
  add_number(Config::GFX_VR_WRIST_SCREEN_SIZE, Config::GFX_VR_WRIST_SCREEN_SIZE_MIN,
             Config::GFX_VR_WRIST_SCREEN_SIZE_MAX, 10, QStringLiteral("%"), true);
  add_number(Config::GFX_VR_WRIST_SCREEN_OPACITY, Config::GFX_VR_WRIST_SCREEN_OPACITY_MIN, 100, 10,
             QStringLiteral("%"), true);
  add_number(Config::GFX_VR_WRIST_SCREEN_ANGLE, 0, Config::GFX_VR_WRIST_SCREEN_ANGLE_MAX, 5,
             QStringLiteral("°"), true);
  add_number(Config::GFX_VR_WRIST_SCREEN_ARM, -Config::GFX_VR_WRIST_SCREEN_ARM_MAX,
             Config::GFX_VR_WRIST_SCREEN_ARM_MAX, 1, QStringLiteral(" cm"), true);
  AddChoice<int>(layout, HEADSET, Config::GFX_VR_MOTION_CONTROLS,
                 {{tr("Off"), 0},
                  {tr("Right Controller"), 1},
                  {tr("Left Controller"), 2},
                  {tr("Headset"), 3}});
  AddChoice<int>(layout, ALL, Config::GFX_VR_TOUCHPAD_TOUCH,
                 {{tr("Tap for Input"), 0}, {tr("Click for Input"), 1}});
  AddChoice<int>(layout, ALL, Config::GFX_VR_TOUCHPAD_SIDE,
                 {{tr("Left"), 0}, {tr("Right"), 1}, {tr("Both"), 2}});
  AddChoice<int>(layout, ALL, Config::GFX_VR_TOUCHPAD_TOUCH_LEFT,
                 {{tr("Tap for Input"), 0}, {tr("Click for Input"), 1}});
  AddChoice<int>(layout, ALL, Config::GFX_VR_POINTER_DOT,
                 {{tr("Off"), 0}, {tr("While Touching"), 1}, {tr("Always"), 2}});
  AddBool(layout, ALL, Config::GFX_VR_TOUCHPAD_RECENTRE);
  m_for_wrist.emplace_back(false, AddBool(layout, HEADSET, Config::GFX_VR_DETACH_SCREENS));
  AddBool(layout, ALL, Config::GFX_VR_SWAP_SCREENS);
  AddBool(layout, ALL, Config::GFX_VR_HIDE_SECONDARY_SCREEN);
  AddBool(layout, HEADSET, Config::GFX_VR_GAZE_DIM_SECONDARY);
  add_number(Config::GFX_VR_GAZE_DIM_AMOUNT, 0, 100, 10, QStringLiteral("%"), std::nullopt,
             HEADSET);
}

void VRSettingsPage::AddImmersive()
{
  // In the headset; its rows other than Immersive Mode only in Immersive (as the VR menu).
  auto* const layout = AddGroup(tr("Immersive"), HEADSET);

  // Off is Stereoscopic 3D. The saved values are the Display row's, so they stay.
  m_immersive_mode = AddChoice<OpenXRPresentationMode>(
      layout, ALL, Config::GFX_VR_PRESENTATION_MODE,
      {{tr("Off"), OpenXRPresentationMode::StereoScreen},
       {tr("On"), OpenXRPresentationMode::Immersive}});
  connect(m_immersive_mode, &QComboBox::currentIndexChanged, this,
          &VRSettingsPage::OnDisplayChosen);

  AddSlider(layout, Immersive, Config::GFX_VR_UNITS_PER_METER, Config::GFX_VR_UNITS_PER_METER_MIN,
            Config::GFX_VR_UNITS_PER_METER_MAX, Config::GFX_VR_UNITS_PER_METER_STEP,
            FormatWorldScale, nullptr, ConfigFloatSlider::ScaleMode::Exponential);
  AddSlider(layout, Immersive, Config::GFX_VR_STEREO_SEPARATION, Config::GFX_VR_STEREO_SEPARATION_MIN,
            Config::GFX_VR_STEREO_SEPARATION_MAX, Config::GFX_VR_STEREO_SEPARATION_STEP,
            [](float value) { return QString::asprintf("%.0f%%", value); });
  AddSlider(layout, Immersive, Config::GFX_VR_LEAN_BACK_ANGLE, Config::GFX_VR_LEAN_BACK_ANGLE_MIN,
            Config::GFX_VR_LEAN_BACK_ANGLE_MAX, Config::GFX_VR_LEAN_BACK_ANGLE_STEP,
            [](float value) { return QString::asprintf("%.1f°", value); },
            &Config::GFX_VR_ENABLE_LEAN_BACK_ANGLE);
  AddSlider(layout, Immersive, Config::GFX_VR_CAMERA_FORWARD, Config::GFX_VR_CAMERA_FORWARD_MIN,
            Config::GFX_VR_CAMERA_FORWARD_MAX, Config::GFX_VR_CAMERA_FORWARD_STEP, FormatMeters,
            &Config::GFX_VR_ENABLE_CAMERA_FORWARD);
  AddSlider(layout, Immersive, Config::GFX_VR_CAMERA_HEIGHT, Config::GFX_VR_CAMERA_HEIGHT_MIN,
            Config::GFX_VR_CAMERA_HEIGHT_MAX, Config::GFX_VR_CAMERA_HEIGHT_STEP, FormatMeters,
            &Config::GFX_VR_ENABLE_CAMERA_HEIGHT);
  AddBool(layout, Immersive, Config::GFX_VR_ENABLE_CAMERA_ANCHOR);
  AddSlider(layout, Immersive, Config::GFX_VR_CAMERA_ANCHOR_SMOOTHING,
            Config::GFX_VR_CAMERA_ANCHOR_SMOOTHING_MIN, Config::GFX_VR_CAMERA_ANCHOR_SMOOTHING_MAX,
            Config::GFX_VR_CAMERA_ANCHOR_SMOOTHING_STEP,
            [](float value) { return QString::asprintf("%.2f", value); });
  AddBool(layout, Immersive, Config::GFX_VR_ENABLE_CONTROLLER_ANCHOR);
  AddBool(layout, Immersive, Config::GFX_VR_REMOVE_BARS);
  AddBool(layout, Immersive, Config::GFX_VR_SCREEN_WHILE_ZOOMED);
}

void VRSettingsPage::AddHeadset()
{
  auto* const layout = AddGroup(tr("Headset"), HEADSET);

  m_refresh_rate =
      AddChoice<int>(layout, ALL, Config::GFX_VR_REQUESTED_REFRESH_RATE,
                     {{tr("Off"), Config::GFX_VR_REQUESTED_REFRESH_RATE_AUTO},
                      {tr("60 Hz"), Config::GFX_VR_REQUESTED_REFRESH_RATE_60},
                      {tr("72 Hz"), Config::GFX_VR_REQUESTED_REFRESH_RATE_72},
                      {tr("90 Hz"), Config::GFX_VR_REQUESTED_REFRESH_RATE_90},
                      {tr("120 Hz"), Config::GFX_VR_REQUESTED_REFRESH_RATE_120}});
#ifdef ENABLE_VR
  SetChoiceTips(m_refresh_rate, VR::UI::SettingId::RefreshRate);
#endif
  AddSlider(layout, ALL, Config::GFX_VR_RESOLUTION_SCALE, Config::GFX_VR_RESOLUTION_SCALE_MIN,
            Config::GFX_VR_RESOLUTION_SCALE_MAX, Config::GFX_VR_RESOLUTION_SCALE_STEP,
            [](float value) { return QString::asprintf("%.2fx", value); });
  auto* const frame_pacing =
      AddChoice<bool>(layout, ALL, Config::GFX_VR_EAGER_HEARTBEAT,
                      {{tr("Every Refresh"), true}, {tr("Match Game"), false}});
#ifdef ENABLE_VR
  SetChoiceTips(frame_pacing, VR::UI::SettingId::FramePacing);
#endif
  // The VR controllers are the Wii Remotes in both displays.
  AddBool(layout, TWO_EYES, Config::GFX_VR_WIIMOTE_MOTION_MODEL);
  AddSlider(layout, TWO_EYES, Config::GFX_VR_WIIMOTE_MOTION_PITCH, -45.0f, 45.0f, 1.0f,
            [](float value) { return QString::asprintf("%.0f°", value); });
  AddSlider(layout, TWO_EYES, Config::GFX_VR_GAMMA, Config::GFX_VR_GAMMA_MIN,
            Config::GFX_VR_GAMMA_MAX, Config::GFX_VR_GAMMA_STEP, [](float value) {
              return value <= 1.01f ? tr("Off") : QString::asprintf("%.1f", value);
            });
  auto* const super_resolution =
      AddChoice<int>(layout, TWO_EYES, Config::GFX_VR_SUPER_RESOLUTION,
                     {{tr("Off"), 0}, {tr("AMD CAS"), 1}, {tr("SGSR 1"), 2}});
#ifdef ENABLE_VR
  SetChoiceTips(super_resolution, VR::UI::SettingId::SuperResolution);
#endif
  AddSlider(layout, TWO_EYES, Config::GFX_VR_SUPER_RESOLUTION_SHARPNESS, 0.0f, 100.0f, 5.0f,
            [](float value) { return QStringLiteral("%1%").arg(value, 0, 'f', 0); });
#ifdef ENABLE_VR
  // Under Super Resolution, as in the VR menu and Azahar VR. Frame Generation waits for Black
  // Frame Insertion (Performance) to be off.
  auto* const frame_gen =
      AddChoice<int>(layout, Screen3D, Config::GFX_VR_FRAME_GEN,
                     {{tr("Off"), 0}, {tr("2x"), 1}, {tr("3x"), 2}, {tr("60"), 3}, {tr("90"), 4},
                      {tr("120"), 5}});
  SetChoiceTips(frame_gen, VR::UI::SettingId::FrameGen);
  const auto lock_frame_gen = [frame_gen] {
    frame_gen->setEnabled(!Config::Get(Config::GFX_VR_MOTION_CLARITY));
  };
  connect(&Settings::Instance(), &Settings::ConfigChanged, frame_gen, lock_frame_gen);
  lock_frame_gen();
  if (!m_layer)  // a file in the user folder, not a setting
  {
    auto* const import = new QPushButton(tr("Import Lossless.dll"));
    import->setToolTip(tr("Copies Lossless.dll from your Lossless Scaling install so Frame "
                          "Generation can use it."));
    connect(import, &QPushButton::clicked, this, [import] { ImportLossless(import); });
    AddRow(layout, Screen3D, nullptr, import);
  }
  AddSlider(layout, Screen3D, Config::GFX_VR_FRAME_GEN_FLOW, 25.0f, 100.0f, 5.0f,
            [](float value) { return QStringLiteral("%1%").arg(value, 0, 'f', 0); });
#endif
  // One row, as the VR menu and Azahar VR: it follows the eyes where the headset and GPU can,
  // with its rings under it (only shown there), and is fixed elsewhere.
  [[maybe_unused]] auto* const foveation =
      AddChoice<int>(layout, Immersive, Config::GFX_VR_FOVEATION_LEVEL,
                 {{tr("Off"), 0}, {tr("Low"), 1}, {tr("Medium"), 2}, {tr("High"), 3}});
#ifdef ENABLE_VR
  if (VR::OpenXRManager::CanOfferEyeTrackedFoveation() ||
      (m_console == Console::WiiU && g_backend_info.bCanVRShadingRateEFB))
  {
    const auto ring_sizes = [](u32 low, u32 high) {
      std::vector<std::pair<QString, int>> sizes;
      for (u32 pct = low; pct <= high; pct += VR::Foveation::RING_PCT_STEP)
        sizes.emplace_back(QStringLiteral("%1%").arg(pct), static_cast<int>(pct));
      return sizes;
    };
    const std::vector<std::pair<QString, int>> rates = {
        {tr("Full"), 0}, {tr("1/2"), 1}, {tr("1/4"), 2}, {tr("1/8"), 3}, {tr("1/16"), 4}};
    std::vector<QWidget*> rings{
        AddChoice<int>(layout, Immersive, Config::GFX_VR_FOVEATION_INNER_RING,
                       ring_sizes(VR::Foveation::MIN_INNER_PCT, VR::Foveation::MAX_INNER_PCT)),
        AddChoice<int>(layout, Immersive, Config::GFX_VR_FOVEATION_MIDDLE_RING,
                       ring_sizes(VR::Foveation::MIN_MIDDLE_PCT, VR::Foveation::MAX_MIDDLE_PCT)),
        AddChoice<int>(layout, Immersive, Config::GFX_VR_FOVEATION_MIDDLE_RATE, rates),
        AddChoice<int>(layout, Immersive, Config::GFX_VR_FOVEATION_OUTER_RATE, rates)};
    // Greyed out while Foveated Rendering is Off (the VR menu hides them).
    const auto lock_rings = [this, rings] {
      const bool on = Read(Config::GFX_VR_FOVEATION_LEVEL) > Config::GFX_VR_FOVEATION_LEVEL_OFF;
      for (QWidget* const ring : rings)
        ring->setEnabled(on);
    };
    connect(&Settings::Instance(), &Settings::ConfigChanged, rings.front(), lock_rings);
    lock_rings();
    // A level sets its rings, as in the VR menu.
    connect(foveation, &QComboBox::activated, this, [this] {
      const auto preset = VR::Foveation::PresetRings(Read(Config::GFX_VR_FOVEATION_LEVEL));
      if (!preset)
        return;
      const auto set = [this](const Config::Info<int>& setting, u32 value) {
        if (m_layer)
          m_layer->Set(setting, static_cast<int>(value));
        else
          Config::SetBaseOrCurrent(setting, static_cast<int>(value));
      };
      {
        const Config::ConfigChangeCallbackGuard guard;
        set(Config::GFX_VR_FOVEATION_INNER_RING, preset->inner_pct);
        set(Config::GFX_VR_FOVEATION_MIDDLE_RING, preset->middle_pct);
        set(Config::GFX_VR_FOVEATION_MIDDLE_RATE, preset->middle_rate);
        set(Config::GFX_VR_FOVEATION_OUTER_RATE, preset->outer_rate);
      }
      Config::OnConfigChanged();
    });
  }
#endif
  AddBool(layout, Immersive, Config::GFX_VR_FOVEATION_DYNAMIC);
  // On Linux, Immersive's picture is always opaque (VulkanOpenXR turns coverage off there), so
  // only the room around a screen can be seen.
#if defined(_WIN32)
  AddBackground(layout, TWO_EYES);
  auto* const key_color = AddChoice<int>(layout, TWO_EYES, Config::GFX_VR_CHROMA_KEY_COLOR,
                                         {{tr("Green"), 0}, {tr("Blue"), 1}, {tr("Magenta"), 2}});
#else
  AddBackground(layout, Screen3D);
  auto* const key_color = AddChoice<int>(layout, Screen3D, Config::GFX_VR_CHROMA_KEY_COLOR,
                                         {{tr("Green"), 0}, {tr("Blue"), 1}, {tr("Magenta"), 2}});
#endif
#ifdef ENABLE_VR
  SetChoiceTips(key_color, VR::UI::SettingId::KeyColor);
#endif
}

void VRSettingsPage::AddBackground(QGridLayout* layout, unsigned displays)
{
  // As the VR menu's Background: unset, Passthrough says; Passthrough is written with it.
  const std::vector<std::pair<QString, int>> choices{
      {tr("Black"), 0}, {tr("Passthrough"), 1}, {tr("Chroma Key"), 2}};
  auto* const background = new ToolTipComboBox;
  for (const auto& [name, value] : choices)
    background->addItem(name, value);
#ifdef ENABLE_VR
  SetChoiceTips(background, VR::UI::SettingId::Background);
#endif
  const Text text = GetText(Config::GFX_VR_BACKGROUND.GetLocation());
  background->SetTitle(text.label);
  background->SetDescription(text.description);
  background->setFocusPolicy(Qt::StrongFocus);
  background->installEventFilter(this);
  const auto refresh = [this, background] {
    const int value =
        Config::VRBackgroundOf(Read(Config::GFX_VR_BACKGROUND), Read(Config::GFX_VR_PASSTHROUGH));
    const QSignalBlocker blocker(background);
    background->setCurrentIndex(background->findData(value));
  };
  connect(background, &QComboBox::currentIndexChanged, this, [this, background](int index) {
    const int value = background->itemData(index).toInt();
    const auto set = [this](const auto& setting, auto number) {
      if (m_layer)
        m_layer->Set(setting, number);
      else
        Config::SetBaseOrCurrent(setting, number);
    };
    {
      Config::ConfigChangeCallbackGuard guard;
      set(Config::GFX_VR_PASSTHROUGH, value == 1);
      set(Config::GFX_VR_BACKGROUND, value);
    }
    if (m_layer)
      Config::OnConfigChanged();
  });
  connect(&Settings::Instance(), &Settings::ConfigChanged, background, refresh);
  refresh();
  AddRow(layout, displays, MakeLabel(Config::GFX_VR_BACKGROUND.GetLocation()), background);
}

QVBoxLayout* VRSettingsPage::AddAdvanced()
{
  auto* const button = new QToolButton;
  button->setText(tr("Advanced"));
  button->setCheckable(true);
  button->setAutoRaise(true);
  button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
  button->setArrowType(Qt::RightArrow);
  m_layout->addWidget(button, 0, Qt::AlignLeft);

  auto* const box = new QWidget;
  box->hide();
  m_layout->addWidget(box);
  auto* const box_layout = new QVBoxLayout(box);
  box_layout->setContentsMargins(0, 0, 0, 0);

  connect(button, &QToolButton::toggled, box, [button, box](bool open) {
    button->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);
    box->setVisible(open);
  });

  auto* const tracking = AddGroup(tr("Tracking and Speed"), HEADSET, box_layout);
  m_reference_space_mode = AddChoice<OpenXRReferenceSpaceMode>(
      tracking, ALL, Config::GFX_VR_REFERENCE_SPACE_MODE,
      {{tr("Where You Are"), OpenXRReferenceSpaceMode::Local},
       {tr("Play Area, Your Height"), OpenXRReferenceSpaceMode::StageHeight},
       {tr("Play Area"), OpenXRReferenceSpaceMode::Stage}});
  AddChoice<OpenXRTrackingMode>(tracking, Immersive, Config::GFX_VR_TRACKING_MODE,
                                {{tr("Turn and Move"), OpenXRTrackingMode::Full6DoF},
                                 {tr("Turn Only"), OpenXRTrackingMode::Rotation3DoF},
                                 {tr("Off"), OpenXRTrackingMode::None}});
  m_forced_vbi_frequency =
      AddChoice<int>(tracking, ALL, Config::GFX_VR_FORCED_VBI_FREQUENCY,
                     {{tr("Headset Rate"), Config::GFX_VR_FORCED_VBI_FREQUENCY_AUTO},
                      {tr("Off"), Config::GFX_VR_FORCED_VBI_FREQUENCY_OFF},
                      {tr("72 Hz"), Config::GFX_VR_FORCED_VBI_FREQUENCY_72},
                      {tr("90 Hz"), Config::GFX_VR_FORCED_VBI_FREQUENCY_90},
                      {tr("120 Hz"), Config::GFX_VR_FORCED_VBI_FREQUENCY_120}});
  m_multiview = AddBool(tracking, Immersive, Config::GFX_VR_USE_VULKAN_MULTIVIEW);
  AddBool(tracking, Immersive, Config::GFX_VR_EFB_FOVEATION);
  AddBool(tracking, Immersive, Config::GFX_VR_SMART_EFB_FOVEATION);
#ifndef BOTOVR_STEAMVR
  AddChoice<OpenXRMirrorView>(tracking, HEADSET, Config::GFX_VR_MIRROR_VIEW,
                              {{tr("Both Eyes"), OpenXRMirrorView::BothEyes},
                               {tr("Left Eye"), OpenXRMirrorView::LeftEye},
                               {tr("Right Eye"), OpenXRMirrorView::RightEye},
                               {tr("None"), OpenXRMirrorView::None}});
#endif

  auto* const fixes = AddGroup(tr("Game Fixes"), TWO_EYES, box_layout);
  m_exact_screen_depth = AddBool(fixes, Immersive, Config::GFX_VR_EXACT_SCREEN_DEPTH);
  m_auto_native_efb_effects = AddBool(fixes, Immersive, Config::GFX_VR_AUTO_NATIVE_EFB_EFFECTS);
  AddBool(fixes, Immersive, Config::GFX_VR_PANES_ON_SCREEN);
  AddBool(fixes, Immersive, Config::GFX_VR_ORTHO_SCISSOR_FIX);
  AddBool(fixes, Immersive, Config::GFX_VR_DISABLE_CPU_CULL);
  AddBool(fixes, Immersive, Config::GFX_VR_HEAD_CPU_CULL);
  AddBool(fixes, Immersive, Config::GFX_VR_DOLPHINXR_RENDER_FIXES);
  AddBool(fixes, Immersive, Config::GFX_VR_DETECT_SKYBOX);
  AddBool(fixes, Immersive, Config::GFX_VR_SKIP_BACKGROUND_FILL);
  AddBool(fixes, Immersive, Config::GFX_VR_PER_EYE_SCREEN_COPIES);
  AddBool(fixes, Immersive, Config::GFX_VR_DETECT_RENDER_TARGETS);
  AddBool(fixes, Immersive, Config::GFX_VR_FRAME_SIZE_FROM_XFB);
  AddBool(fixes, Immersive, Config::GFX_VR_DONT_CLEAR_SCREEN);
  m_thermal_visor_fix = AddBool(fixes, ALL, Config::GFX_VR_METROID_THERMAL_VISOR_FIX);

  auto* const clear_efb = Prepare(
      new ConfigSlider(Config::GFX_VR_CLEAR_EFB_MIN, Config::GFX_VR_CLEAR_EFB_MAX,
                       Config::GFX_VR_CLEAR_EFB_COPIES, m_layer, Config::GFX_VR_CLEAR_EFB_STEP,
                       m_global_layer));
  auto* const clear_efb_value = new QLabel;
  const auto update_clear_efb = [clear_efb, clear_efb_value] {
    clear_efb_value->setText(clear_efb->value() == 0 ? tr("Off") :
                                                       QString::number(clear_efb->value()));
  };
  update_clear_efb();
  connect(clear_efb, &ConfigSlider::valueChanged, clear_efb, update_clear_efb);
  AddRow(fixes, Immersive,
         new ConfigSliderLabel(GetText(clear_efb->GetLocation()).label + QLatin1Char(':'),
                               clear_efb),
         clear_efb, clear_efb_value);
  AddSlider(fixes, Immersive, Config::GFX_VR_HEAD_LOCKED_CURVATURE,
            Config::GFX_VR_HEAD_LOCKED_CURVATURE_MIN, Config::GFX_VR_HEAD_LOCKED_CURVATURE_MAX,
            Config::GFX_VR_HEAD_LOCKED_CURVATURE_STEP, [](float value) {
              return value <= 0.001f ? tr("Off") : QString::asprintf("%.2f", value);
            });

#if defined(_WIN32)
  auto* const passthrough = AddGroup(tr("Passthrough"), TWO_EYES, box_layout);
  AddBool(passthrough, ALL, Config::GFX_VR_PASSTHROUGH_REMOVE_BLACK_BG);
  AddBool(passthrough, ALL, Config::GFX_VR_PASSTHROUGH_REMOVE_BLACK_CLEARS);
  AddSlider(passthrough, ALL, Config::GFX_VR_PASSTHROUGH_SCENE_OPACITY,
            Config::GFX_VR_PASSTHROUGH_SCENE_OPACITY_MIN,
            Config::GFX_VR_PASSTHROUGH_SCENE_OPACITY_MAX,
            Config::GFX_VR_PASSTHROUGH_SCENE_OPACITY_STEP,
            [](float value) { return QString::asprintf("%.2f", value); });
  AddChoice<VRPassthroughCoverageMode>(passthrough, ALL, Config::GFX_VR_PASSTHROUGH_COVERAGE_MODE,
                                       {{tr("Exact"), VRPassthroughCoverageMode::Exact},
                                        {tr("Fast"), VRPassthroughCoverageMode::Fast}});
  QWidget* const passthrough_group = passthrough->parentWidget();
  const auto update_passthrough_backend = [passthrough_group] {
    passthrough_group->setEnabled(Config::Get(Config::MAIN_GFX_BACKEND) == "Vulkan");
  };
  connect(&Settings::Instance(), &Settings::ConfigChanged, passthrough_group,
          update_passthrough_backend);
  update_passthrough_backend();
#endif

  auto* const shaders = AddGroup(tr("Shaders"), ALL, box_layout);
  AddBool(shaders, ALL, Config::GFX_VR_LOAD_CUSTOM_SHADERS);

  auto* const performance = AddGroup(tr("Performance"), TWO_EYES, box_layout);
  AddBool(performance, TWO_EYES, Config::GFX_VR_DYNAMIC_RESOLUTION);
  if (!m_layer)  // it writes the VR menu's scope
  {
    auto* const optimize = new QPushButton(tr("Optimize"));
    optimize->setToolTip(
        tr("Measures 10 seconds of play, then sets Internal Resolution and Dynamic "
           "Resolution."));
    connect(optimize, &QPushButton::clicked, this, [] { VR::Optimize::Ask(); });
    AddRow(performance, TWO_EYES, nullptr, optimize);
  }
  if (!m_layer)  // not per game: these are read once, or are a log
  {
#ifndef _WIN32
    AddBool(performance, TWO_EYES, Config::GFX_VR_PIN_EMULATION_CORES);
#endif
    AddBool(performance, TWO_EYES, Config::GFX_VR_PERFORMANCE_HINT);
    AddBool(performance, ALL, Config::GFX_VULKAN_RECORDING_WORKER);
  }
  AddBool(performance, TWO_EYES, Config::GFX_VR_ASYNC_EFB_COPIES);
  AddBool(performance, TWO_EYES, Config::GFX_VR_NON_BLOCKING_PERF_QUERIES);
  AddBool(performance, Immersive, Config::GFX_VR_SKIP_OVERWRITTEN_CLEARS);
  AddBool(performance, TWO_EYES, Config::GFX_VR_SPLIT_GPU_WORK);
  if (!m_layer)
    AddBool(performance, TWO_EYES, Config::GFX_VR_PERF_LOG);
  // Last, as in the VR menu's Graphics and Azahar VR's.
  AddBool(performance, Screen3D, Config::GFX_VR_MOTION_CLARITY);
  return box_layout;
}

// ---- VRPane ------------------------------------------------------------------------------------

VRPane::VRPane(QWidget* parent) : QWidget(parent)
{
  auto* const main_layout = new QVBoxLayout(this);

  m_page = new VRSettingsPage(this, main_layout);
  m_page->AddDisplay();
  AddScreenRows(m_page->AddScreen());
  if constexpr (WiiU::IS_SUPPORTED)
    m_page->AddWiiUScreens();
  m_page->AddImmersive();
  m_page->AddHeadset();
  AddMenuAndPointers();
  AddAutosave();
  AddOnline();
  AddFastForward();
  AddTools(m_page->AddAdvanced());

  connect(m_page->m_forced_vbi_frequency, &QComboBox::currentIndexChanged, this,
          [](int) { Config::SetBaseOrCurrent(Config::GFX_VR_AUTO_VBI_FROM_HMD, false); });

  const auto update_thermal_visor_fix = [](bool checked) {
    if (Config::Get(Config::GFX_VR_METROID_D3D_THERMAL_PALETTE_FIX) != checked)
      Config::SetBaseOrCurrent(Config::GFX_VR_METROID_D3D_THERMAL_PALETTE_FIX, checked);
  };
  connect(m_page->m_thermal_visor_fix, &QCheckBox::toggled, this, update_thermal_visor_fix);
  update_thermal_visor_fix(m_page->m_thermal_visor_fix->isChecked());

  // Immersive VR only changes these two options' defaults (see GetVRExactScreenDepth). Show the
  // value in effect; the options stay editable, and a change here is saved.
  const auto update_immersive_screen_options = [this] {
    const bool immersive_vr =
        Config::Get(Config::GFX_VR_PRESENTATION_MODE) == OpenXRPresentationMode::Immersive;
    const QSignalBlocker exact_screen_depth_blocker(m_page->m_exact_screen_depth);
    const QSignalBlocker auto_native_efb_effects_blocker(m_page->m_auto_native_efb_effects);
    m_page->m_exact_screen_depth->setChecked(GetVRExactScreenDepth(immersive_vr));
    m_page->m_auto_native_efb_effects->setChecked(GetVRAutoNativeEfbEffects(immersive_vr));
  };
  connect(m_page->m_immersive_mode, &QComboBox::currentIndexChanged, this,
          [update_immersive_screen_options](int) { update_immersive_screen_options(); });
  connect(&Settings::Instance(), &Settings::ConfigChanged, this, update_immersive_screen_options);
  update_immersive_screen_options();

  auto* const actions_layout = new QHBoxLayout;
  actions_layout->addStretch();
  auto* const reset_settings = new QPushButton(tr("Reset VR Settings"));
  connect(reset_settings, &QPushButton::clicked, this, &VRPane::ResetSettings);
  actions_layout->addWidget(reset_settings);
  main_layout->addLayout(actions_layout);

  m_page->Finish();

  connect(&Settings::Instance(), &Settings::EmulationStateChanged, this,
          &VRPane::OnEmulationStateChanged);
  OnEmulationStateChanged(Core::GetState(Core::System::GetInstance()));
}

void VRPane::AddScreenRows(QGridLayout* layout)
{
  // A game's own is in its Properties, as Dolphin's Stereoscopy has it. Whole steps, as the VR menu.
  // 3D Depth Off greys it out.
  m_page->NeedsDepth(layout, m_page->AddSlider(layout, VRSettingsPage::Screen3D,
                                               Config::GFX_STEREO_CONVERGENCE, 0.0f,
                                               Config::GFX_STEREO_CONVERGENCE_MAXIMUM, 1.0f,
                                               FormatPlain));

  constexpr unsigned screen = VRSettingsPage::Screen3D | VRSettingsPage::Screen2D;
  m_page->AddBool(layout, screen, Config::GFX_VR_LOCK_SCREEN);
  auto* const reset_screen = new QPushButton(tr("Reset Position"));
  reset_screen->setToolTip(tr("Puts the screen back in front of you, at its usual distance and size."));
  connect(reset_screen, &QPushButton::clicked, this, &VRPane::ResetScreen);
  m_page->AddRow(layout, screen, nullptr, reset_screen);
}

void VRPane::AddMenuAndPointers()
{
  auto* const layout = m_page->AddGroup(tr("Menu and Pointers"), VRSettingsPage::HEADSET);
  // Main.cpp reads it in Game Mode only.
  if (Host::IsGameMode())
  {
    m_page->AddChoice<int>(layout, VRSettingsPage::ALL, Config::MAIN_INTERFACE_WINDOW_SCALE,
                           {{tr("100%"), 100}, {tr("150%"), 150}, {tr("200%"), 200}});
  }
  m_page->AddBool(layout, VRSettingsPage::ALL, Config::GFX_VR_POINTER_BEAMS);
#ifdef __linux__
  // Where the headset can read it (FrameUI/mouse_feed.h).
  m_page->AddChoice<int>(layout, VRSettingsPage::ALL, Config::GFX_VR_MOUSE_MODE,
                         {{tr("Secondary Screen"), 0}, {tr("Pointer"), 1}});
  m_page->AddChoice<int>(layout, VRSettingsPage::ALL, Config::GFX_VR_CURSOR_SPEED,
                         {{tr("0.5x"), 0}, {tr("0.7x"), 1}, {tr("1x"), 2}, {tr("1.4x"), 3}, {tr("2x"), 4}});
  m_page->AddBool(layout, VRSettingsPage::ALL, Config::GFX_VR_MOUSE_RECENTRE);
#endif
  m_page->AddBool(layout, VRSettingsPage::ALL, Config::GFX_VR_TOASTS);
  m_page->AddBool(layout, VRSettingsPage::ALL, Config::GFX_VR_MENU_SOUNDS);
  m_page->AddChoice<int>(layout, VRSettingsPage::ALL, Config::MAIN_FAST_FORWARD_SPEED,
                         {{tr("150%"), 150}, {tr("200%"), 200}, {tr("300%"), 300}, {tr("400%"), 400}});
  m_page->AddBool(layout, VRSettingsPage::ALL, Config::GFX_VR_MENU_PAUSES_GAME);
  if (Config::VR_CONTROLLERS_CAN_BE_CHOSEN)
  {
    auto* const controllers =
        m_page->AddChoice<int>(layout, VRSettingsPage::ALL, Config::GFX_VR_CONTROLLERS,
                               {{tr("Automatic"), 0},
                                {tr("Steam Frame"), 1},
                                {tr("Meta Quest"), 2},
                                {tr("Valve Index"), 3},
                                {tr("Vive XR Elite / Focus 3"), 4}});
#ifdef ENABLE_VR
    SetChoiceTips(controllers, VR::UI::SettingId::Controllers);
#endif
  }
  m_page->AddBool(layout, VRSettingsPage::ALL, Config::GFX_VR_L3_SWITCHES_DISPLAY);
  m_page->AddBool(layout, VRSettingsPage::ALL, Config::GFX_VR_SHOW_STATS);
  m_page->AddChoice<int>(layout, VRSettingsPage::ALL, Config::GFX_VR_STATS_POSITION,
                         {{tr("In Front"), 0}, {tr("On Wrist"), 1}});
}

// The Online tab of the VR menu. Signing in is in Tools > Achievements.
void VRPane::AddOnline()
{
  auto* const layout = m_page->AddGroup(tr("Online"), VRSettingsPage::ALL);
#ifdef USE_RETRO_ACHIEVEMENTS
  auto* const enabled = m_page->AddBool(layout, VRSettingsPage::ALL, Config::RA_ENABLED);
  // The client runs only while it is on.
  connect(enabled, &QCheckBox::toggled, this, [this](bool on) {
    if (on)
      AchievementManager::GetInstance().Init(reinterpret_cast<void*>(window()->winId()));
    else
      AchievementManager::GetInstance().Shutdown();
  });
  auto* const hardcore = m_page->AddBool(layout, VRSettingsPage::ALL, Config::RA_HARDCORE_ENABLED);
  auto* const popups = m_page->AddBool(layout, VRSettingsPage::ALL, Config::RA_POPUPS_ENABLED);
  auto* const position = m_page->AddChoice<int>(layout, VRSettingsPage::ALL,
                                                Config::RA_POPUP_POSITION,
                                                {{tr("Top Left"), 0},
                                                 {tr("Top Middle"), 1},
                                                 {tr("Top Right"), 2},
                                                 {tr("Centre"), 3},
                                                 {tr("Bottom Left"), 4},
                                                 {tr("Bottom Middle"), 5},
                                                 {tr("Bottom Right"), 6}});
  // Names: most are products, the same in every language.
  std::vector<std::pair<QString, int>> sounds;
  for (const VR::UI::UnlockSoundInfo& info : VR::UI::GetUnlockSounds())
    sounds.emplace_back(QString::fromUtf8(info.name), static_cast<int>(sounds.size()));
  auto* const gamecube_sound = m_page->AddChoice<int>(layout, VRSettingsPage::ALL,
                                                      Config::RA_UNLOCK_SOUND_GAMECUBE, sounds);
  auto* const wii_sound =
      m_page->AddChoice<int>(layout, VRSettingsPage::ALL, Config::RA_UNLOCK_SOUND_WII, sounds);
  auto* const progress = m_page->AddBool(layout, VRSettingsPage::ALL, Config::RA_PROGRESS_ENABLED);
  auto* const challenges =
      m_page->AddBool(layout, VRSettingsPage::ALL, Config::RA_CHALLENGE_INDICATORS_ENABLED);
  auto* const leaderboard =
      m_page->AddBool(layout, VRSettingsPage::ALL, Config::RA_LEADERBOARD_TRACKER_ENABLED);
  const auto update = [=] {
    const bool on = enabled->isChecked();
    for (QWidget* const w : std::initializer_list<QWidget*>{hardcore, popups, gamecube_sound, wii_sound, progress,
                                                            challenges, leaderboard})
      w->setEnabled(on);
    position->setEnabled(on && popups->isChecked());
  };
  connect(enabled, &QCheckBox::toggled, this, update);
  connect(popups, &QCheckBox::toggled, this, update);
  update();
#endif

  auto* const key_label = new QLabel(tr("SteamGridDB Key"));
  auto* const key = new QLineEdit(QString::fromStdString(VR::UI::GetSteamGridDbKey()));
  key->setEchoMode(QLineEdit::PasswordEchoOnEdit);
  key->setToolTip(tr("Finds covers on SteamGridDB with your own key, from its API page."));
  connect(key, &QLineEdit::editingFinished, this,
          [key] { VR::UI::SetSteamGridDbKey(key->text().toStdString()); });
  m_page->AddRow(layout, VRSettingsPage::ALL, key_label, key);

  if (!UICommon::COVERS_ARE_SHOWN)
    return;
  auto* const download = new QPushButton(tr("Download Thumbnails"));
  download->setToolTip(tr("Downloads covers for the games that have none."));
  auto* const result = new QLabel;
  auto* const timer = new QTimer(download);
  const auto show = [download, result, timer] {
    const VR::UI::ThumbnailsDownload state = VR::UI::GetThumbnailsDownload();
    download->setEnabled(state.percent < 0);
    download->setText(state.percent < 0 ? tr("Download Thumbnails") :
                                          tr("Downloading \u00b7 %1%").arg(state.percent));
    result->setText(QString::fromStdString(state.result));
    result->setVisible(!state.result.empty());
    if (state.percent < 0)
      timer->stop();
  };
  connect(timer, &QTimer::timeout, download, show);
  connect(download, &QPushButton::clicked, download, [key, show, timer] {
    // The key may still be in the box.
    VR::UI::SetSteamGridDbKey(key->text().toStdString());
    if (const VR::UI::GamesHost* const host = VR::UI::GetGamesHost())
      host->download_thumbnails();
    timer->start(200);
    show();
  });
  m_page->AddRow(layout, VRSettingsPage::ALL, nullptr, download);
  m_page->AddRow(layout, VRSettingsPage::ALL, nullptr, result);
  timer->start(200);
  show();
}

void VRPane::AddAutosave()
{
  auto* const group_layout = m_page->AddGroup(tr("Saves"), VRSettingsPage::ALL);
  auto* const enabled =
      m_page->AddBool(group_layout, VRSettingsPage::ALL, Config::MAIN_AUTOSAVE_ENABLED);

  auto* const options = new QWidget;
  m_page->AddRow(group_layout, VRSettingsPage::ALL, nullptr, options);
  auto* const options_layout = new QGridLayout(options);
  options_layout->setContentsMargins(0, 0, 0, 0);
  options_layout->setColumnStretch(1, 1);

  // As the VR menu has them.
  std::vector<std::pair<QString, u32>> minutes;
  for (const u32 m : {1u, 2u, 5u, 10u, 15u})
    minutes.emplace_back(tr("%1 min").arg(m), m);
  auto* const every = m_page->AddChoice<u32>(options_layout, VRSettingsPage::ALL,
                                             Config::MAIN_AUTOSAVE_MINUTES, minutes);

  auto* const keep =
      m_page->Prepare(new ConfigSliderU32(1, 10, Config::MAIN_AUTOSAVE_KEEP));
  auto* const keep_value = new QLabel;
  keep_value->setMinimumWidth(keep_value->fontMetrics().horizontalAdvance(QStringLiteral("00")));
  const auto update_keep = [keep, keep_value] {
    keep_value->setText(QString::number(keep->value()));
  };
  update_keep();
  connect(keep, &ConfigSliderU32::valueChanged, keep, update_keep);
  m_page->AddRow(options_layout, VRSettingsPage::ALL,
                 VRSettingsPage::MakeLabel(keep->GetLocation()), keep, keep_value);

  const auto update = [options, every] {
    options->setVisible(Config::Get(Config::MAIN_AUTOSAVE_ENABLED));
    // For a number of minutes from the config file that is not in the list.
    every->setPlaceholderText(tr("%1 min").arg(Config::Get(Config::MAIN_AUTOSAVE_MINUTES)));
  };
  connect(enabled, &QCheckBox::toggled, this, update);
  connect(&Settings::Instance(), &Settings::ConfigChanged, this, update);
  update();
}

void VRPane::AddFastForward()
{
  auto* const layout = m_page->AddGroup(tr("Fast Forward"), VRSettingsPage::ALL);
  auto* const fast_forward_audio =
      m_page->AddChoice<int>(layout, VRSettingsPage::ALL, Config::MAIN_FAST_FORWARD_AUDIO,
                             {{tr("Sped Up"), 0}, {tr("Normal Pitch"), 1}, {tr("Muted"), 2}});
#ifdef ENABLE_VR
  SetChoiceTips(fast_forward_audio, VR::UI::SettingId::FastForwardAudio);
#endif
}

void VRPane::AddTools(QVBoxLayout* layout)
{
  auto* const tools_layout =
      m_page->AddGroup(tr("Developer Tools"), VRSettingsPage::ALL, layout);

  auto* add_hide_object_code_btn = new QPushButton(tr("Add Hide Object Code"));
  connect(add_hide_object_code_btn, &QPushButton::clicked, this, [this] {
    const std::string game_id = SConfig::GetInstance().GetGameID();
    if (game_id.empty() || game_id == "00000000")
    {
      QMessageBox::information(this, tr("No Game Running"),
                               tr("Start a game before adding Hide Object codes."));
      return;
    }

    auto codes = HideObjectEngine::LoadFromINI(game_id);
    HideObjectAddEditDialog dialog(this, nullptr, codes);
    if (dialog.exec() == QDialog::Accepted)
    {
      codes.push_back(dialog.GetResult());
      HideObjectEngine::SaveToINI(game_id, codes);
      HideObjectEngine::Engine::GetInstance().ApplyCodes(codes);
    }
    else
    {
      // Restore the active code set if temporary brute-force values were applied.
      HideObjectEngine::Engine::GetInstance().ApplyCodes(codes);
    }
  });
  tools_layout->addWidget(add_hide_object_code_btn, 0, 0);

  auto* shader_hunter_btn = new QPushButton(tr("Shader Hunter"));
  connect(shader_hunter_btn, &QPushButton::clicked, this, [this] {
    const std::string game_id = SConfig::GetInstance().GetGameID();
    if (game_id.empty() || game_id == "00000000")
    {
      QMessageBox::information(this, tr("No Game Running"),
                               tr("Start a game before searching for shaders."));
      return;
    }

    if (m_shader_hunter_widget)
    {
      m_shader_hunter_widget->show();
      m_shader_hunter_widget->raise();
      m_shader_hunter_widget->activateWindow();
      return;
    }

    m_shader_hunter_widget = new ShaderHunterWidget(this);
    m_shader_hunter_widget->setAttribute(Qt::WA_DeleteOnClose, true);
    m_shader_hunter_widget->show();
    connect(m_shader_hunter_widget, &QObject::destroyed, this,
            [this] { m_shader_hunter_widget = nullptr; });
  });
  tools_layout->addWidget(shader_hunter_btn, 1, 0);

  auto* culling_finder_btn = new QPushButton(tr("Culling Code Finder"));
  connect(culling_finder_btn, &QPushButton::clicked, this, [this] {
    const std::string game_id = SConfig::GetInstance().GetGameID();
    if (game_id.empty() || game_id == "00000000")
    {
      QMessageBox::information(this, tr("No Game Running"),
                               tr("Start a game before searching for culling codes."));
      return;
    }

    if (m_culling_finder_widget)
    {
      m_culling_finder_widget->show();
      m_culling_finder_widget->raise();
      m_culling_finder_widget->activateWindow();
      return;
    }

    m_culling_finder_widget = new CullingCodeFinderWidget(this);
    m_culling_finder_widget->setAttribute(Qt::WA_DeleteOnClose, true);
    m_culling_finder_widget->show();
    connect(m_culling_finder_widget, &QObject::destroyed, this,
            [this] { m_culling_finder_widget = nullptr; });
  });
  tools_layout->addWidget(culling_finder_btn, 2, 0);

  auto* const log_draws = new QCheckBox(tr("Log Draws"));
  log_draws->setToolTip(
      tr("Log every draw call with projection, viewport, scissor, and shader hashes.\n"
         "Also logs EFB clear operations. Use to identify how visual elements are drawn.\n"
         "Open Log Configuration and enable INFO for Video to see the output.\n"
         "WARNING: generates a LOT of log output — enable briefly, then disable."));
  log_draws->setChecked(ShaderHunter::GetInstance().IsDebugLogging());
  connect(log_draws, &QCheckBox::toggled, this,
          [](bool checked) { ShaderHunter::GetInstance().SetDebugLogging(checked); });
  tools_layout->addWidget(log_draws, 3, 0);
}

void VRPane::OnEmulationStateChanged(Core::State state)
{
  const bool running = state != Core::State::Uninitialized;
  m_page->m_flat->setEnabled(!running);
  m_page->m_immersive_mode->setEnabled(!running);
  m_page->m_refresh_rate->setEnabled(!running);
  m_page->m_reference_space_mode->setEnabled(!running);
  m_page->m_multiview->setEnabled(!running);
}

// Reset Position of the VR menu.
void VRPane::ResetScreen()
{
  {
    Config::ConfigChangeCallbackGuard guard;
    for (const auto* setting : {&Config::GFX_VR_SCREEN_DISTANCE, &Config::GFX_VR_SCREEN_SIZE,
                                &Config::GFX_VR_SCREEN_YAW, &Config::GFX_VR_SCREEN_PITCH})
    {
      Config::SetBaseOrCurrent(*setting, setting->GetDefaultValue());
    }
  }
#ifdef ENABLE_VR
  if (VR::g_openxr)
    VR::g_openxr->RequestFlatScreenReanchor();
#endif
}

void VRPane::ResetSettings()
{
  Config::ConfigChangeCallbackGuard guard;

  const auto reset = [](const auto&... settings) {
    (Config::SetBaseOrCurrent(settings, settings.GetDefaultValue()), ...);
  };

  // Display
  reset(Config::GFX_VR_ENABLE_OPENXR, Config::GFX_VR_FLAT_SCREEN, Config::GFX_VR_STEREO_SCREEN,
        Config::GFX_VR_PRESENTATION_MODE);

  // Screen
  reset(Config::GFX_VR_VIRTUAL_SCREEN, Config::GFX_VR_SCREEN_DISTANCE, Config::GFX_VR_SCREEN_SIZE,
        Config::GFX_VR_SCREEN_YAW, Config::GFX_VR_SCREEN_PITCH, Config::GFX_VR_HUD_THICKNESS,
        Config::GFX_VR_SCREEN_DEPTH, Config::GFX_VR_3D_CONVERSION, Config::GFX_STEREO_CONVERGENCE,
        Config::GFX_VR_LAYER_SEPARATION, Config::GFX_VR_SCREEN_HUD_DEPTH,
        Config::GFX_VR_WINDOW_PARALLAX, Config::GFX_VR_MOTION_CLARITY, Config::GFX_VR_LOCK_SCREEN);

  // Two screens
  reset(Config::GFX_VR_SCREEN_LAYOUT, Config::GFX_VR_SCREEN_GAP,
        Config::GFX_VR_SECONDARY_SCREEN_SIZE, Config::GFX_VR_WRIST_SCREEN_SIZE,
        Config::GFX_VR_WRIST_SCREEN_OPACITY, Config::GFX_VR_WRIST_SCREEN_ANGLE,
        Config::GFX_VR_WRIST_SCREEN_ARM, Config::GFX_VR_GAZE_DIM_SECONDARY,
        Config::GFX_VR_GAZE_DIM_AMOUNT,
        Config::GFX_VR_MOTION_CONTROLS, Config::GFX_VR_TOUCHPAD_TOUCH,
        Config::GFX_VR_TOUCHPAD_SIDE, Config::GFX_VR_TOUCHPAD_TOUCH_LEFT,
        Config::GFX_VR_POINTER_DOT, Config::GFX_VR_TOUCHPAD_RECENTRE,
        Config::GFX_VR_MOUSE_MODE, Config::GFX_VR_CURSOR_SPEED, Config::GFX_VR_MOUSE_RECENTRE,
        Config::GFX_VR_DETACH_SCREENS,
        Config::GFX_VR_SWAP_SCREENS, Config::GFX_VR_HIDE_SECONDARY_SCREEN,
        Config::GFX_VR_SECONDARY_SCREEN_PLACED, Config::GFX_VR_SECONDARY_SCREEN_DISTANCE,
        Config::GFX_VR_SECONDARY_SCREEN_YAW, Config::GFX_VR_SECONDARY_SCREEN_PITCH);

  // Immersive
  reset(Config::GFX_VR_UNITS_PER_METER, Config::GFX_VR_STEREO_SEPARATION,
        Config::GFX_VR_ENABLE_LEAN_BACK_ANGLE, Config::GFX_VR_LEAN_BACK_ANGLE,
        Config::GFX_VR_ENABLE_CAMERA_FORWARD, Config::GFX_VR_CAMERA_FORWARD,
        Config::GFX_VR_ENABLE_CAMERA_HEIGHT, Config::GFX_VR_CAMERA_HEIGHT,
        Config::GFX_VR_ENABLE_CAMERA_ANCHOR, Config::GFX_VR_CAMERA_ANCHOR_SMOOTHING,
        Config::GFX_VR_ENABLE_CONTROLLER_ANCHOR, Config::GFX_VR_REMOVE_BARS,
        Config::GFX_VR_SCREEN_WHILE_ZOOMED,
        Config::GFX_VR_WIIMOTE_MOTION_MODEL, Config::GFX_VR_WIIMOTE_MOTION_PITCH);

  // Headset
  reset(Config::GFX_VR_REQUESTED_REFRESH_RATE, Config::GFX_VR_RESOLUTION_SCALE,
        Config::GFX_VR_EAGER_HEARTBEAT, Config::GFX_VR_GAMMA, Config::GFX_VR_FOVEATION_LEVEL,
        Config::GFX_VR_FOVEATION_DYNAMIC, Config::GFX_VR_PASSTHROUGH, Config::GFX_VR_BACKGROUND,
        Config::GFX_VR_CHROMA_KEY_COLOR, Config::GFX_VR_SUPER_RESOLUTION,
        Config::GFX_VR_SUPER_RESOLUTION_SHARPNESS, Config::GFX_VR_FRAME_GEN,
        Config::GFX_VR_FRAME_GEN_FLOW);

  // Menu and Pointers
  reset(Config::GFX_VR_POINTER_BEAMS, Config::GFX_VR_TOASTS, Config::GFX_VR_MENU_SOUNDS,
        Config::GFX_VR_SHOW_STATS, Config::GFX_VR_STATS_POSITION, Config::MAIN_FAST_FORWARD_SPEED,
        Config::GFX_VR_MENU_PAUSES_GAME, Config::GFX_VR_CONTROLLERS,
        Config::GFX_VR_L3_SWITCHES_DISPLAY);

#ifdef USE_RETRO_ACHIEVEMENTS
  // Online: the account and the SteamGridDB key stay.
  reset(Config::RA_HARDCORE_ENABLED, Config::RA_POPUPS_ENABLED, Config::RA_POPUP_POSITION,
        Config::RA_UNLOCK_SOUND_GAMECUBE, Config::RA_UNLOCK_SOUND_WII, Config::RA_PROGRESS_ENABLED,
        Config::RA_CHALLENGE_INDICATORS_ENABLED, Config::RA_LEADERBOARD_TRACKER_ENABLED);
#endif

  // Advanced
  reset(Config::GFX_VR_REFERENCE_SPACE_MODE, Config::GFX_VR_TRACKING_MODE,
        Config::GFX_VR_FORCED_VBI_FREQUENCY, Config::GFX_VR_AUTO_VBI_FROM_HMD,
        Config::GFX_VR_USE_VULKAN_MULTIVIEW, Config::GFX_VR_EFB_FOVEATION,
        Config::GFX_VR_SMART_EFB_FOVEATION, Config::GFX_VR_MIRROR_VIEW,
        Config::GFX_VR_PANES_ON_SCREEN, Config::GFX_VR_ORTHO_SCISSOR_FIX,
        Config::GFX_VR_DISABLE_CPU_CULL, Config::GFX_VR_HEAD_CPU_CULL,
        Config::GFX_VR_DOLPHINXR_RENDER_FIXES,
        Config::GFX_VR_DETECT_SKYBOX, Config::GFX_VR_SKIP_BACKGROUND_FILL,
        Config::GFX_VR_PER_EYE_SCREEN_COPIES, Config::GFX_VR_DETECT_RENDER_TARGETS,
        Config::GFX_VR_FRAME_SIZE_FROM_XFB, Config::GFX_VR_DONT_CLEAR_SCREEN,
        Config::GFX_VR_METROID_THERMAL_VISOR_FIX, Config::GFX_VR_METROID_D3D_THERMAL_PALETTE_FIX,
        Config::GFX_VR_CLEAR_EFB_COPIES, Config::GFX_VR_HEAD_LOCKED_CURVATURE,
        Config::GFX_VR_LOAD_CUSTOM_SHADERS, Config::GFX_VR_PASSTHROUGH_REMOVE_BLACK_BG,
        Config::GFX_VR_PASSTHROUGH_REMOVE_BLACK_CLEARS, Config::GFX_VR_PASSTHROUGH_SCENE_OPACITY,
        Config::GFX_VR_PASSTHROUGH_COVERAGE_MODE);
  // Unset rather than written, so Immersive VR's own defaults apply again
  // (GetVRExactScreenDepth / GetVRAutoNativeEfbEffects).
  Config::DeleteKey(Config::LayerType::Base, Config::GFX_VR_EXACT_SCREEN_DEPTH);
  Config::DeleteKey(Config::LayerType::Base, Config::GFX_VR_AUTO_NATIVE_EFB_EFFECTS);
}
