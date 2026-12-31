// Copyright 2017 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <cmath>
#include <string>

#include "Common/Config/Config.h"

enum class AspectMode : int;
enum class ShaderCompilationMode : int;
enum class StereoMode : int;
enum class StereoPerEyeResolution : int;
enum class TextureFilteringMode : int;
enum class AnisotropicFilteringMode : int;
enum class OutputResamplingMode : int;
enum class ColorCorrectionRegion : int;
enum class TriState : int;
enum class FrameDumpResolutionType : int;
enum class VertexLoaderType : int;
enum class VR3DConversion : int;
enum class OpenXRMirrorView : int;
enum class OpenXRReferenceSpaceMode : int;
enum class OpenXRTrackingMode : int;
enum class OpenXRPresentationMode : int;
enum class VRPassthroughCoverageMode : int;

namespace Config
{
// Configuration Information

// Graphics.Hardware

extern const Info<bool> GFX_VSYNC;
extern const Info<int> GFX_ADAPTER;

// Graphics.Settings

extern const Info<bool> GFX_WIDESCREEN_HACK;
extern const Info<AspectMode> GFX_ASPECT_RATIO;
extern const Info<int> GFX_CUSTOM_ASPECT_RATIO_WIDTH;
extern const Info<int> GFX_CUSTOM_ASPECT_RATIO_HEIGHT;
extern const Info<AspectMode> GFX_SUGGESTED_ASPECT_RATIO;
extern const Info<u32> GFX_WIDESCREEN_HEURISTIC_TRANSITION_THRESHOLD;
extern const Info<float> GFX_WIDESCREEN_HEURISTIC_ASPECT_RATIO_SLOP;
extern const Info<float> GFX_WIDESCREEN_HEURISTIC_STANDARD_RATIO;
extern const Info<float> GFX_WIDESCREEN_HEURISTIC_WIDESCREEN_RATIO;
extern const Info<bool> GFX_CROP_TO_ASPECT_RATIO;
extern const Info<bool> GFX_CROP_CUSTOM;
extern const Info<int> GFX_CROP_CUSTOM_LEFT;
extern const Info<int> GFX_CROP_CUSTOM_TOP;
extern const Info<int> GFX_CROP_CUSTOM_RIGHT;
extern const Info<int> GFX_CROP_CUSTOM_BOTTOM;
extern const Info<int> GFX_SAFE_TEXTURE_CACHE_COLOR_SAMPLES;
extern const Info<bool> GFX_SHOW_FPS;
extern const Info<bool> GFX_SHOW_FTIMES;
extern const Info<bool> GFX_SHOW_VPS;
extern const Info<bool> GFX_SHOW_VTIMES;
extern const Info<bool> GFX_SHOW_GRAPHS;
extern const Info<bool> GFX_SHOW_SPEED;
extern const Info<bool> GFX_SHOW_SPEED_COLORS;
extern const Info<bool> GFX_MOVABLE_PERFORMANCE_METRICS;
extern const Info<int> GFX_PERF_SAMP_WINDOW;
extern const Info<bool> GFX_SHOW_NETPLAY_PING;
extern const Info<bool> GFX_SHOW_NETPLAY_MESSAGES;
extern const Info<bool> GFX_LOG_RENDER_TIME_TO_FILE;
extern const Info<bool> GFX_OVERLAY_STATS;
extern const Info<bool> GFX_OVERLAY_PROJ_STATS;
extern const Info<bool> GFX_OVERLAY_SCISSOR_STATS;
extern const Info<bool> GFX_OVERLAY_SHADER_FLAGS;
extern const Info<bool> GFX_OVERLAY_SHADER_HUNTING;
extern const Info<bool> GFX_SHOW_INTERNAL_RESOLUTION;
extern const Info<bool> GFX_DUMP_TEXTURES;
extern const Info<bool> GFX_DUMP_MIP_TEXTURES;
extern const Info<bool> GFX_DUMP_BASE_TEXTURES;
extern const Info<int> GFX_TEXTURE_PNG_COMPRESSION_LEVEL;
extern const Info<bool> GFX_HIRES_TEXTURES;
extern const Info<bool> GFX_CACHE_HIRES_TEXTURES;
extern const Info<bool> GFX_DUMP_EFB_TARGET;
extern const Info<bool> GFX_DUMP_XFB_TARGET;
extern const Info<bool> GFX_DUMP_FRAMES_AS_IMAGES;
extern const Info<bool> GFX_USE_LOSSLESS;
extern const Info<std::string> GFX_DUMP_FORMAT;
extern const Info<std::string> GFX_DUMP_CODEC;
extern const Info<std::string> GFX_DUMP_PIXEL_FORMAT;
extern const Info<std::string> GFX_DUMP_ENCODER;
extern const Info<std::string> GFX_DUMP_PATH;
extern const Info<int> GFX_BITRATE_KBPS;
extern const Info<FrameDumpResolutionType> GFX_FRAME_DUMPS_RESOLUTION_TYPE;
extern const Info<int> GFX_PNG_COMPRESSION_LEVEL;
extern const Info<bool> GFX_ENABLE_GPU_TEXTURE_DECODING;
extern const Info<bool> GFX_ENABLE_PIXEL_LIGHTING;
extern const Info<bool> GFX_FAST_DEPTH_CALC;
extern const Info<u32> GFX_MSAA;
extern const Info<bool> GFX_SSAA;
extern const Info<int> GFX_EFB_SCALE;
extern const Info<int> GFX_MAX_EFB_SCALE;
extern const Info<bool> GFX_TEXFMT_OVERLAY_ENABLE;
extern const Info<bool> GFX_TEXFMT_OVERLAY_CENTER;
extern const Info<bool> GFX_ENABLE_WIREFRAME;
extern const Info<bool> GFX_DISABLE_FOG;
extern const Info<bool> GFX_BORDERLESS_FULLSCREEN;
extern const Info<bool> GFX_ENABLE_VALIDATION_LAYER;
extern const Info<bool> GFX_BACKEND_MULTITHREADING;
// Vulkan only: record state binds and draws on a helper thread (see VKRecordingWorker.h).
// Read when the backend starts; changing it needs a backend restart.
extern const Info<bool> GFX_VULKAN_RECORDING_WORKER;
extern const Info<int> GFX_COMMAND_BUFFER_EXECUTE_INTERVAL;
// Depth of the backend's command list/buffer ring (D3D12 command lists, Vulkan command
// buffers). Read once at device init, so a change applies on the next emulation start.
extern const Info<int> GFX_COMMAND_BUFFERS_IN_FLIGHT;
constexpr int GFX_COMMAND_BUFFERS_IN_FLIGHT_MIN = 2;
constexpr int GFX_COMMAND_BUFFERS_IN_FLIGHT_MAX = 32;
extern const Info<bool> GFX_SHADER_CACHE;
extern const Info<bool> GFX_WAIT_FOR_SHADERS_BEFORE_STARTING;
extern const Info<ShaderCompilationMode> GFX_SHADER_COMPILATION_MODE;
extern const Info<int> GFX_SHADER_COMPILER_THREADS;
extern const Info<int> GFX_SHADER_PRECOMPILER_THREADS;
extern const Info<bool> GFX_SAVE_TEXTURE_CACHE_TO_STATE;
extern const Info<bool> GFX_PREFER_VS_FOR_LINE_POINT_EXPANSION;
extern const Info<bool> GFX_CPU_CULL;

extern const Info<TriState> GFX_MTL_MANUALLY_UPLOAD_BUFFERS;
extern const Info<TriState> GFX_MTL_USE_PRESENT_DRAWABLE;

extern const Info<bool> GFX_SW_DUMP_OBJECTS;
extern const Info<bool> GFX_SW_DUMP_TEV_STAGES;
extern const Info<bool> GFX_SW_DUMP_TEV_TEX_FETCHES;

extern const Info<bool> GFX_PREFER_GLES;

extern const Info<bool> GFX_MODS_ENABLE;

// Graphics.Enhancements

extern const Info<TextureFilteringMode> GFX_ENHANCE_FORCE_TEXTURE_FILTERING;
// NOTE - this is x in (1 << x)
extern const Info<AnisotropicFilteringMode> GFX_ENHANCE_MAX_ANISOTROPY;
extern const Info<OutputResamplingMode> GFX_ENHANCE_OUTPUT_RESAMPLING;
extern const Info<std::string> GFX_ENHANCE_POST_SHADER;
extern const Info<bool> GFX_ENHANCE_FORCE_TRUE_COLOR;
extern const Info<bool> GFX_ENHANCE_DISABLE_COPY_FILTER;
extern const Info<bool> GFX_ENHANCE_ARBITRARY_MIPMAP_DETECTION;
extern const Info<float> GFX_ENHANCE_ARBITRARY_MIPMAP_DETECTION_THRESHOLD;
extern const Info<bool> GFX_ENHANCE_HDR_OUTPUT;

// Color.Correction

static constexpr float GFX_CC_GAME_GAMMA_MIN = 2.2f;
static constexpr float GFX_CC_GAME_GAMMA_MAX = 2.8f;

static constexpr float GFX_CC_DISPLAY_GAMMA_MIN = 2.2f;
static constexpr float GFX_CC_DISPLAY_GAMMA_MAX = 2.4f;

static constexpr float GFX_CC_HDR_PAPER_WHITE_NITS_MIN = 80.f;
static constexpr float GFX_CC_HDR_PAPER_WHITE_NITS_MAX = 500.f;

extern const Info<bool> GFX_CC_CORRECT_COLOR_SPACE;
extern const Info<ColorCorrectionRegion> GFX_CC_GAME_COLOR_SPACE;
extern const Info<bool> GFX_CC_CORRECT_GAMMA;
extern const Info<float> GFX_CC_GAME_GAMMA;
extern const Info<bool> GFX_CC_SDR_DISPLAY_GAMMA_SRGB;
extern const Info<float> GFX_CC_SDR_DISPLAY_CUSTOM_GAMMA;
extern const Info<float> GFX_CC_HDR_PAPER_WHITE_NITS;

// Graphics.Stereoscopy

extern const Info<StereoMode> GFX_STEREO_MODE;
extern const Info<bool> GFX_STEREO_PER_EYE_RESOLUTION_FULL;
extern const Info<float> GFX_STEREO_DEPTH;
extern const Info<float> GFX_STEREO_CONVERGENCE_PERCENTAGE;
extern const Info<bool> GFX_STEREO_SWAP_EYES;
extern const Info<float> GFX_STEREO_CONVERGENCE;
extern const Info<bool> GFX_STEREO_EFB_MONO_DEPTH;
extern const Info<float> GFX_STEREO_DEPTH_PERCENTAGE;

// Stereoscopy pseudo-limits for consistent behavior between enhancements tab and hotkeys.
static constexpr float GFX_STEREO_DEPTH_MAXIMUM = 100;
static constexpr float GFX_STEREO_CONVERGENCE_MAXIMUM = 200;

// Graphics.VR

extern const Info<bool> GFX_VR_ENABLE_OPENXR;
extern const Info<bool> GFX_VR_FLAT_SCREEN;
extern const Info<bool> GFX_VR_STEREO_SCREEN;
extern const Info<OpenXRPresentationMode> GFX_VR_PRESENTATION_MODE;
extern const Info<float> GFX_VR_UNITS_PER_METER;
extern const Info<float> GFX_VR_STEREO_SEPARATION;
extern const Info<bool> GFX_VR_ENABLE_LEAN_BACK_ANGLE;
extern const Info<float> GFX_VR_LEAN_BACK_ANGLE;
extern const Info<bool> GFX_VR_ENABLE_CAMERA_FORWARD;
extern const Info<float> GFX_VR_CAMERA_FORWARD;
extern const Info<bool> GFX_VR_ENABLE_CAMERA_HEIGHT;
extern const Info<float> GFX_VR_CAMERA_HEIGHT;
extern const Info<bool> GFX_VR_ENABLE_CAMERA_ANCHOR;
extern const Info<float> GFX_VR_CAMERA_ANCHOR_SMOOTHING;
extern const Info<bool> GFX_VR_ENABLE_CONTROLLER_ANCHOR;

static constexpr float GFX_VR_UNITS_PER_METER_MIN = 0.1f;
static constexpr float GFX_VR_UNITS_PER_METER_MAX = 2000.0f;
static constexpr float GFX_VR_UNITS_PER_METER_STEP = 0.1f;
static constexpr float GFX_VR_STEREO_SEPARATION_MIN = 0.0f;
static constexpr float GFX_VR_STEREO_SEPARATION_MAX = 200.0f;
static constexpr float GFX_VR_STEREO_SEPARATION_STEP = 1.0f;
static constexpr float GFX_VR_LEAN_BACK_ANGLE_MIN = -45.0f;
static constexpr float GFX_VR_LEAN_BACK_ANGLE_MAX = 45.0f;
static constexpr float GFX_VR_LEAN_BACK_ANGLE_STEP = 0.1f;
static constexpr float GFX_VR_CAMERA_FORWARD_MIN = -20.0f;
static constexpr float GFX_VR_CAMERA_FORWARD_MAX = 20.0f;
static constexpr float GFX_VR_CAMERA_FORWARD_STEP = 0.1f;
static constexpr float GFX_VR_CAMERA_HEIGHT_MIN = -20.0f;
static constexpr float GFX_VR_CAMERA_HEIGHT_MAX = 20.0f;
static constexpr float GFX_VR_CAMERA_HEIGHT_STEP = 0.1f;
static constexpr float GFX_VR_CAMERA_ANCHOR_SMOOTHING_MIN = 0.0f;
static constexpr float GFX_VR_CAMERA_ANCHOR_SMOOTHING_MAX = 0.95f;
static constexpr float GFX_VR_CAMERA_ANCHOR_SMOOTHING_STEP = 0.05f;

extern const Info<bool> GFX_VR_VIRTUAL_SCREEN;
extern const Info<float> GFX_VR_SCREEN_DISTANCE;
extern const Info<float> GFX_VR_SCREEN_SIZE;
// Where the screen is, degrees from straight ahead (positive is left, and up).
extern const Info<float> GFX_VR_SCREEN_YAW;
extern const Info<float> GFX_VR_SCREEN_PITCH;
extern const Info<bool> GFX_VR_LOCK_SCREEN;
// Degrees the screen is bent round you: 0 (flat), 15, 30, 45, 60, 75 or 90.
extern const Info<int> GFX_VR_SCREEN_CURVE;
// The Secondary Screen, a Wii U game's GamePad (VR::UI::PlaceSecondScreen). 0 Stacked, 1 Side by Side,
// 2 Wrist (Stacked where there is no headset or no hand to put it on).
extern const Info<int> GFX_VR_SCREEN_LAYOUT;
// 0 (joined) to 20; 4 is the layout's own place.
extern const Info<int> GFX_VR_SCREEN_GAP;
// Percent, 25 to 1000.
extern const Info<int> GFX_VR_SECONDARY_SCREEN_SIZE;
// Wrist: percent, degrees round the wrist from its back, and Arm Position in centimetres
// (wrist_screen.h).
extern const Info<int> GFX_VR_WRIST_SCREEN_SIZE;
extern const Info<int> GFX_VR_WRIST_SCREEN_OPACITY;
extern const Info<int> GFX_VR_WRIST_SCREEN_ANGLE;
extern const Info<int> GFX_VR_WRIST_SCREEN_ARM;
// What moves a Wii U GamePad without motion controls of its own in the mapping: 0 nothing, 1 the right
// controller, 2 the left one, 3 the headset. The hand that isn't it has the Wrist screen.
extern const Info<int> GFX_VR_MOTION_CONTROLS;
// A gamepad's touchpad on the GamePad's screen: WiiUTouchpad.h's TouchpadMode, TouchpadSide and
// PointerDot.
extern const Info<int> GFX_VR_TOUCHPAD_TOUCH;
extern const Info<int> GFX_VR_TOUCHPAD_SIDE;
extern const Info<int> GFX_VR_TOUCHPAD_TOUCH_LEFT;
extern const Info<int> GFX_VR_POINTER_DOT;
// A drag that runs into an edge of the GamePad's screen lifts and touches again at the middle: a
// touchpad's (Azahar VR has it off), the mouse's (on).
extern const Info<bool> GFX_VR_TOUCHPAD_RECENTRE;
extern const Info<bool> GFX_VR_MOUSE_RECENTRE;
// The mouse in the headset (FrameUI/mouse.h): 0 a cursor on the GamePad's screen, 1 a pointer as a
// controller's. Its speed: 0 to 4, 2 is normal.
extern const Info<int> GFX_VR_MOUSE_MODE;
extern const Info<int> GFX_VR_CURSOR_SPEED;
extern const Info<bool> GFX_VR_MOUSE_HINT_SHOWN;
extern const Info<bool> GFX_VR_DETACH_SCREENS;
extern const Info<bool> GFX_VR_SWAP_SCREENS;
extern const Info<bool> GFX_VR_HIDE_SECONDARY_SCREEN;
extern const Info<bool> GFX_VR_GAZE_DIM_SECONDARY;
extern const Info<int> GFX_VR_GAZE_DIM_AMOUNT;
// Its own place with Detach Screens, once a screen was moved.
extern const Info<bool> GFX_VR_SECONDARY_SCREEN_PLACED;
extern const Info<float> GFX_VR_SECONDARY_SCREEN_DISTANCE;
extern const Info<float> GFX_VR_SECONDARY_SCREEN_YAW;
extern const Info<float> GFX_VR_SECONDARY_SCREEN_PITCH;
// Stereoscopic 3D, percent of natural 3D: at 100 the farthest things are as far apart on the screen
// as the eyes, and depth is true to the screen's distance.
extern const Info<float> GFX_VR_SCREEN_DEPTH;
// Stereoscopic 3D of a Wii U game, which only draws one picture: a VR3DConversion.
extern const Info<VR3DConversion> GFX_VR_3D_CONVERSION;
// Stereoscopic 3D: the 2D HUD nearer (below 0) or farther (above 0) than the screen, in percent of
// natural 3D's shift at infinity. 0 is off.
extern const Info<float> GFX_VR_SCREEN_HUD_DEPTH;
// Stereoscopic 3D of a 2D game: how far apart the layers of its scene are (VR/Layers/SceneDepth.h),
// 0 to 6 as Azahar VR's. 0 leaves it as the game draws it.
extern const Info<float> GFX_VR_LAYER_SEPARATION;
// Stereoscopic 3D: the head's sideways move is added to both eyes' 3D shift, so the screen acts like
// a window.
extern const Info<bool> GFX_VR_WINDOW_PARALLAX;
// Flat, with no headset: Stereoscopic 3D's two eyes in the window (Azahar VR's Stereoscopic 3D
// Mode). 0 Off, 1 Side by Side (each eye half the width), 2 Side by Side Full Width. VR ignores it.
extern const Info<int> GFX_VR_FLAT_SIDE_BY_SIDE;
extern const Info<bool> GFX_VR_POINTER_BEAMS;
extern const Info<bool> GFX_VR_TOASTS;
extern const Info<bool> GFX_VR_MENU_PAUSES_GAME;
// L3 held 1 s switches Stereoscopic 3D and Immersive. Off: the hold does nothing and the game
// gets L3 as it is.
extern const Info<bool> GFX_VR_L3_SWITCHES_DISPLAY;
// Edit Controls: a button pressed for a control is added to it instead of swapped (PadEdit).
extern const Info<bool> GFX_VR_SHARE_BUTTONS;
// Which controllers the VR controls are for: 0 Automatic (what the runtime reports), 1 Steam Frame,
// 2 Meta Quest, 3 Valve Index, 4 Vive XR Elite / Focus 3. PC VR only (BOTOVR_PC): the Frame has
// its own, and a Quest's are found.
extern const Info<int> GFX_VR_CONTROLLERS;
#ifdef BOTOVR_PC
constexpr bool VR_CONTROLLERS_CAN_BE_CHOSEN = true;
#else
constexpr bool VR_CONTROLLERS_CAN_BE_CHOSEN = false;
#endif
// The VR menu's sounds (FrameUI/ui_sound.h).
extern const Info<bool> GFX_VR_MENU_SOUNDS;
extern const Info<bool> GFX_VR_SHOW_STATS;
// 0: in front of you, 1: on the left wrist.
extern const Info<int> GFX_VR_STATS_POSITION;
extern const Info<float> GFX_VR_HEAD_LOCKED_CURVATURE;
extern const Info<bool> GFX_VR_DONT_CLEAR_SCREEN;
extern const Info<bool> GFX_VR_LOAD_CUSTOM_SHADERS;
// No CPU culling at all in VR (0.9.1's "Show Missing Objects"); wins over HeadCPUCull.
extern const Info<bool> GFX_VR_DISABLE_CPU_CULL;
// Off: CPU culling in VR as in 0.9.1 (CPU Cull setting, the game's view). On: the head cone.
extern const Info<bool> GFX_VR_HEAD_CPU_CULL;
// The VR controllers' Wii Remote motion from dolphinXR (gyro from the pose, accelerometer lever,
// fixed pointer range, timed off-screen hide). WiimoteMotionPitch only applies with it on.
extern const Info<bool> GFX_VR_WIIMOTE_MOTION_MODEL;
extern const Info<float> GFX_VR_WIIMOTE_MOTION_PITCH;
// The VR pointer's calibration for a game (per game, in GameSettingsVR): what puts the game's
// cursor where the controller's aim meets the screen. A game turns the angle between the remote
// and the sensor bar into a cursor position with its own scale: the yaw and the pitch of the
// emulated remote, in degrees, that carry the cursor from one edge of the screen to the other.
// Most games also shift the cursor for where they assume the sensor bar is: its elevation seen
// from a remote aimed at the screen's centre, in degrees, positive above. Games read the Wii's
// sensor bar position, so there is a set for each position. The defaults fit most games (Mario
// Kart Wii, Wii Sports Resort, Super Mario Galaxy, Skyward Sword, Zack & Wiki): about 19 degrees,
// and the bar 4.5 degrees above the aim with the Wii's sensor bar on top, 4.2 below with it at
// the bottom. Wii Sports and Wii Play change their scale with the position, and Metroid Prime 3
// does not shift the cursor (25.6 and 26.3 degrees, 0): their profiles set their own. INI-only.
extern const Info<float> GFX_VR_POINTER_TOP_YAW_RANGE;
extern const Info<float> GFX_VR_POINTER_TOP_PITCH_RANGE;
extern const Info<float> GFX_VR_POINTER_TOP_BAR_ELEVATION;
extern const Info<float> GFX_VR_POINTER_BOTTOM_YAW_RANGE;
extern const Info<float> GFX_VR_POINTER_BOTTOM_PITCH_RANGE;
extern const Info<float> GFX_VR_POINTER_BOTTOM_BAR_ELEVATION;
extern const Info<int> GFX_VR_GAZE_RAM_COPIES;
static constexpr int GFX_VR_GAZE_RAM_COPIES_OFF = 0;
static constexpr int GFX_VR_GAZE_RAM_COPIES_HEAD = 1;
static constexpr int GFX_VR_GAZE_RAM_COPIES_VIEW = 2;
extern const Info<bool> GFX_VR_PER_EYE_SCREEN_COPIES;
extern const Info<OpenXRMirrorView> GFX_VR_MIRROR_VIEW;
extern const Info<OpenXRReferenceSpaceMode> GFX_VR_REFERENCE_SPACE_MODE;
extern const Info<OpenXRTrackingMode> GFX_VR_TRACKING_MODE;
extern const Info<bool> GFX_VR_USE_OPENXR_PLAY_SPACE_CENTER;
extern const Info<int> GFX_VR_FORCED_VBI_FREQUENCY;
extern const Info<int> GFX_VR_REQUESTED_REFRESH_RATE;
// Dedicated XR frame-pacing thread: owns xrWaitFrame/xrBeginFrame/xrEndFrame and
// re-submits the last frame at HMD cadence when the game runs slower (replaces the
// legacy Opcode Replay). INI-only escape hatch; disable to fall back to the inline
// synchronous frame flow.
extern const Info<bool> GFX_VR_USE_XR_PACING_THREAD;
// Android big.LITTLE: pin the CPU (JIT) and Video threads to dedicated performance cores
// so they never migrate onto a slow core or contend with each other. INI-only escape
// hatch; default on for Android/Quest.
extern const Info<bool> GFX_VR_PIN_EMULATION_CORES;
// Pacing thread heartbeat mode. Eager (default on standalone): re-submit the last frame
// at HMD cadence to fill every compositor slot — best where the runtime has no motion
// smoothing (Quest standalone). Lazy (default on PC): pace to the game's cadence so the
// runtime's SSW/ASW motion smoothing engages; heartbeat only as a keep-alive.
extern const Info<bool> GFX_VR_EAGER_HEARTBEAT;
// Black Frame Insertion (Azahar VR's Motion Clarity): Stereoscopic 3D's screen is black on the
// refreshes after a picture's first (FrameUI/motion_clarity.h). Off by default.
extern const Info<bool> GFX_VR_MOTION_CLARITY;
// Performance: all off by default, and with all of them off nothing is different.
extern const Info<bool> GFX_VR_DYNAMIC_RESOLUTION;
extern const Info<bool> GFX_VR_PERFORMANCE_HINT;
extern const Info<bool> GFX_VR_ASYNC_EFB_COPIES;
extern const Info<bool> GFX_VR_EFB_COPY_DIAGNOSTICS;
extern const Info<bool> GFX_VR_NON_BLOCKING_PERF_QUERIES;
extern const Info<bool> GFX_VR_SKIP_OVERWRITTEN_CLEARS;
// At 3x Internal Resolution and above: the frame's GPU work is submitted in parts, at the game's
// EFB copies, instead of in one command buffer (VertexManagerBase::OnEFBCopyForSplit).
extern const Info<bool> GFX_VR_SPLIT_GPU_WORK;
extern const Info<bool> GFX_VR_PERF_LOG;
extern const Info<bool> GFX_VR_AUTO_VBI_FROM_HMD;
extern const Info<bool> GFX_VR_EXACT_SCREEN_DEPTH;
// Auto-detect ortho draws sampling EFB copies (bloom, motion blur, post-processing) and render
// them natively over each eye instead of capturing them onto the 2D Virtual Screen.
extern const Info<bool> GFX_VR_AUTO_NATIVE_EFB_EFFECTS;
extern const Info<float> GFX_VR_HUD_THICKNESS;
extern const Info<bool> GFX_VR_REMOVE_BARS;
extern const Info<bool> GFX_VR_FRAME_SIZE_FROM_XFB;
extern const Info<bool> GFX_VR_PANES_ON_SCREEN;
extern const Info<bool> GFX_VR_DETECT_RENDER_TARGETS;
extern const Info<bool> GFX_VR_ORTHO_SCISSOR_FIX;
extern const Info<bool> GFX_VR_DETECT_SKYBOX;
extern const Info<bool> GFX_VR_SKIP_BACKGROUND_FILL;
// dolphinXR's Immersive rendering fixes (projection Y flip, far-depth clear, displaced scenes,
// scissor-aware viewport classes, XFB copy fallbacks, eye-row cache, Prime 2 load rules).
extern const Info<bool> GFX_VR_DOLPHINXR_RENDER_FIXES;
// Immersive: while the game zooms in, as through a scope, its frames are on the virtual screen.
extern const Info<bool> GFX_VR_SCREEN_WHILE_ZOOMED;
extern const Info<bool> GFX_VR_METROID_THERMAL_VISOR_FIX;
extern const Info<bool> GFX_VR_METROID_D3D_THERMAL_PALETTE_FIX;
extern const Info<bool> GFX_VR_PASSTHROUGH;
// Background: 0 Black, 1 Passthrough, 2 Chroma Key (a solid colour behind the screen for Virtual
// Desktop or OBS to remove); -1 unset. Writing it writes GFX_VR_PASSTHROUGH too, for the code that
// reads that. GFX_VR_PASSTHROUGH decides Passthrough (VRBackgroundOf): it is what the renderer
// follows, it is turned off where passthrough cannot run, and an old file may have only it.
extern const Info<int> GFX_VR_BACKGROUND;
constexpr int VRBackgroundOf(int background, bool passthrough)
{
  return passthrough ? 1 : background == 2 ? 2 : 0;
}
// 0 green, 1 blue, 2 magenta.
extern const Info<int> GFX_VR_CHROMA_KEY_COLOR;
// Super Resolution: 0 Off, 1 AMD CAS, 2 SGSR 1 (Data/Sys/Shaders/SuperResolution), and its Sharpness in percent.
extern const Info<int> GFX_VR_SUPER_RESOLUTION;
extern const Info<float> GFX_VR_SUPER_RESOLUTION_SHARPNESS;
// Frame Generation (Lossless Scaling's LSFG, VR/FrameGen.h), Stereoscopic 3D only: 0 Off, 1 2x, 2 3x,
// 3 60 FPS, 4 90 FPS, 5 120 FPS; and its Flow Scale in percent (25-100).
extern const Info<int> GFX_VR_FRAME_GEN;
extern const Info<float> GFX_VR_FRAME_GEN_FLOW;
extern const Info<bool> GFX_VR_PASSTHROUGH_REMOVE_BLACK_BG;
extern const Info<bool> GFX_VR_PASSTHROUGH_REMOVE_BLACK_CLEARS;
extern const Info<float> GFX_VR_PASSTHROUGH_SCENE_OPACITY;
extern const Info<VRPassthroughCoverageMode> GFX_VR_PASSTHROUGH_COVERAGE_MODE;
static constexpr float GFX_VR_PASSTHROUGH_SCENE_OPACITY_MIN = 0.0f;
static constexpr float GFX_VR_PASSTHROUGH_SCENE_OPACITY_MAX = 1.0f;
static constexpr float GFX_VR_PASSTHROUGH_SCENE_OPACITY_STEP = 0.05f;
extern const Info<float> GFX_VR_GAMMA;
extern const Info<int> GFX_VR_CLEAR_EFB_COPIES;
static constexpr int GFX_VR_CLEAR_EFB_MIN = 0;
static constexpr int GFX_VR_CLEAR_EFB_MAX = 640;
static constexpr int GFX_VR_CLEAR_EFB_STEP = 10;
extern const Info<bool> GFX_VR_USE_VULKAN_MULTIVIEW;
extern const Info<bool> GFX_VR_ANDROID_DIRECT_TO_HMD;
extern const Info<bool> GFX_VR_QUEST_CPU_LEVEL_5_HINT;
extern const Info<float> GFX_VR_RESOLUTION_SCALE;
extern const Info<int> GFX_VR_FOVEATION_LEVEL;
extern const Info<bool> GFX_VR_FOVEATION_DYNAMIC;
extern const Info<bool> GFX_VR_EFB_FOVEATION;
// With FoveateEFB: the density map from the eyes' fields of view, and foveation only for the EFB
// passes that measure faster (EFBFoveationScheduler).
extern const Info<bool> GFX_VR_SMART_EFB_FOVEATION;
// The old Eye-Tracked Foveation switch. Foveated Rendering (GFX_VR_FOVEATION_LEVEL) is one row now,
// as Azahar VR's: on, with a headset with eye tracking (XR_EXT_eye_gaze_interaction) and a GPU with
// shading rate images (VK_KHR_fragment_shading_rate), the game's own picture is foveated by rings
// that follow the eyes, in place of the fixed foveation. This key is no longer read for that
// (VideoConfig's vr_eye_tracked_foveation is the level being on); a config with it on and the level
// Off is moved to Medium (FoveationLevelOf).
extern const Info<bool> GFX_VR_EYE_TRACKED_FOVEATION;
// Its rings: percent of half the picture, and rates (0 Full .. 4 1/16, VR/eye_foveation.h).
extern const Info<int> GFX_VR_FOVEATION_INNER_RING;
extern const Info<int> GFX_VR_FOVEATION_MIDDLE_RING;
extern const Info<int> GFX_VR_FOVEATION_MIDDLE_RATE;
extern const Info<int> GFX_VR_FOVEATION_OUTER_RATE;
static constexpr float GFX_VR_RESOLUTION_SCALE_MIN = 0.5f;
static constexpr float GFX_VR_RESOLUTION_SCALE_MAX = 2.0f;
static constexpr float GFX_VR_RESOLUTION_SCALE_STEP = 0.05f;
static constexpr int GFX_VR_FOVEATION_LEVEL_OFF = 0;
static constexpr int GFX_VR_FOVEATION_LEVEL_MEDIUM = 2;
static constexpr int GFX_VR_FOVEATION_LEVEL_MAX = 3;
// Foveated Rendering's level for a config written before it was one row: the old Eye-Tracked
// Foveation switch on with the level Off is Medium, so nobody loses foveation.
constexpr int FoveationLevelOf(int level, bool old_eye_tracked)
{
  return level <= GFX_VR_FOVEATION_LEVEL_OFF && old_eye_tracked ? GFX_VR_FOVEATION_LEVEL_MEDIUM :
                                                                  level;
}

// 3D Depth (GFX_VR_SCREEN_DEPTH, 0 to 100) at 0 is Off: plain 2D, the same picture in both eyes,
// so Convergence, HUD Depth and Window Parallax do nothing either.
constexpr bool IsVRScreenDepthOff(float depth)
{
  return depth < 0.5f;
}
static constexpr float GFX_VR_SCREEN_HUD_DEPTH_MIN = -50.0f;
static constexpr float GFX_VR_SCREEN_HUD_DEPTH_MAX = 50.0f;
static constexpr float GFX_VR_SCREEN_HUD_DEPTH_STEP = 5.0f;
static constexpr float GFX_VR_LAYER_SEPARATION_MAX = 6.0f;
static constexpr float GFX_VR_SCREEN_DISTANCE_MIN = 0.5f;
static constexpr float GFX_VR_SCREEN_DISTANCE_MAX = 10.0f;
static constexpr float GFX_VR_SCREEN_DISTANCE_STEP = 0.1f;
static constexpr float GFX_VR_SCREEN_SIZE_MIN = 0.5f;
static constexpr float GFX_VR_SCREEN_SIZE_MAX = 5.0f;
static constexpr float GFX_VR_SCREEN_SIZE_STEP = 0.1f;
static constexpr int GFX_VR_SCREEN_GAP_MAX = 20;
static constexpr int GFX_VR_WRIST_SCREEN_SIZE_MIN = 50;
static constexpr int GFX_VR_WRIST_SCREEN_SIZE_MAX = 200;
static constexpr int GFX_VR_WRIST_SCREEN_OPACITY_MIN = 20;
static constexpr int GFX_VR_WRIST_SCREEN_ANGLE_MAX = 360;
static constexpr int GFX_VR_WRIST_SCREEN_ARM_MAX = 12;
static constexpr int GFX_VR_SECONDARY_SCREEN_SIZE_MIN = 25;
static constexpr int GFX_VR_SECONDARY_SCREEN_SIZE_MAX = 1000;
static constexpr float GFX_VR_HEAD_LOCKED_CURVATURE_MIN = 0.0f;
static constexpr float GFX_VR_HEAD_LOCKED_CURVATURE_MAX = 5.0f;
static constexpr float GFX_VR_HEAD_LOCKED_CURVATURE_STEP = 0.01f;
static constexpr int GFX_VR_FORCED_VBI_FREQUENCY_AUTO = -1;
static constexpr int GFX_VR_FORCED_VBI_FREQUENCY_OFF = 0;
static constexpr int GFX_VR_FORCED_VBI_FREQUENCY_72 = 72;
static constexpr int GFX_VR_FORCED_VBI_FREQUENCY_90 = 90;
static constexpr int GFX_VR_FORCED_VBI_FREQUENCY_120 = 120;
// The UIs offer 72/90/120; a profile or a VR patch can ask for any rate in this range (a patch
// that sets a game's frame rate to the headset's: 80 or 144 Hz).
static constexpr int GFX_VR_FORCED_VBI_FREQUENCY_MIN = 30;
static constexpr int GFX_VR_FORCED_VBI_FREQUENCY_MAX = 240;
static constexpr int GFX_VR_REQUESTED_REFRESH_RATE_AUTO = 0;
static constexpr int GFX_VR_REQUESTED_REFRESH_RATE_60 = 60;
static constexpr int GFX_VR_REQUESTED_REFRESH_RATE_72 = 72;
static constexpr int GFX_VR_REQUESTED_REFRESH_RATE_90 = 90;
static constexpr int GFX_VR_REQUESTED_REFRESH_RATE_120 = 120;
static constexpr float GFX_VR_HUD_THICKNESS_MIN = 0.0f;
static constexpr float GFX_VR_HUD_THICKNESS_MAX = 1.0f;
static constexpr float GFX_VR_HUD_THICKNESS_STEP = 0.02f;
static constexpr float GFX_VR_GAMMA_MIN = 1.0f;
static constexpr float GFX_VR_GAMMA_MAX = 3.0f;
static constexpr float GFX_VR_GAMMA_STEP = 0.1f;

inline int NormalizeVRForcedVBIFrequency(int frequency)
{
  if (frequency == GFX_VR_FORCED_VBI_FREQUENCY_AUTO ||
      (frequency >= GFX_VR_FORCED_VBI_FREQUENCY_MIN &&
       frequency <= GFX_VR_FORCED_VBI_FREQUENCY_MAX))
  {
    return frequency;
  }
  return GFX_VR_FORCED_VBI_FREQUENCY_OFF;
}

inline int ChooseClosestVRForcedVBIFrequency(float refresh_rate_hz)
{
  if (refresh_rate_hz <= 0.0f)
    return GFX_VR_FORCED_VBI_FREQUENCY_OFF;

  int closest_frequency = GFX_VR_FORCED_VBI_FREQUENCY_72;
  float closest_distance = std::abs(refresh_rate_hz - GFX_VR_FORCED_VBI_FREQUENCY_72);

  constexpr int frequencies[] = {GFX_VR_FORCED_VBI_FREQUENCY_90,
                                 GFX_VR_FORCED_VBI_FREQUENCY_120};
  for (const int frequency : frequencies)
  {
    const float distance = std::abs(refresh_rate_hz - static_cast<float>(frequency));
    if (distance < closest_distance)
    {
      closest_frequency = frequency;
      closest_distance = distance;
    }
  }

  return closest_frequency;
}

// Graphics.Hacks

extern const Info<bool> GFX_HACK_EFB_ACCESS_ENABLE;
extern const Info<bool> GFX_HACK_EFB_DEFER_INVALIDATION;
extern const Info<int> GFX_HACK_EFB_ACCESS_TILE_SIZE;
extern const Info<bool> GFX_HACK_BBOX_ENABLE;
extern const Info<bool> GFX_HACK_FORCE_PROGRESSIVE;
extern const Info<bool> GFX_HACK_SKIP_EFB_COPY_TO_RAM;
extern const Info<u8> GFX_HACK_SKIP_EFB_COPY_TO_RAM_CLEAR_BYTE;
extern const Info<bool> GFX_HACK_SKIP_XFB_COPY_TO_RAM;
extern const Info<bool> GFX_HACK_DISABLE_COPY_TO_VRAM;
extern const Info<bool> GFX_HACK_DEFER_EFB_COPIES;
extern const Info<bool> GFX_HACK_IMMEDIATE_XFB;
extern const Info<bool> GFX_HACK_CAP_IMMEDIATE_XFB;
extern const Info<bool> GFX_HACK_SKIP_DUPLICATE_XFBS;
extern const Info<bool> GFX_HACK_EARLY_XFB_OUTPUT;
extern const Info<bool> GFX_HACK_COPY_EFB_SCALED;
extern const Info<bool> GFX_HACK_EFB_EMULATE_FORMAT_CHANGES;
extern const Info<bool> GFX_HACK_VERTEX_ROUNDING;
extern const Info<bool> GFX_HACK_VI_SKIP;
extern const Info<u32> GFX_HACK_MISSING_COLOR_VALUE;
extern const Info<bool> GFX_HACK_FAST_TEXTURE_SAMPLING;
#ifdef __APPLE__
extern const Info<bool> GFX_HACK_NO_MIPMAPPING;
#endif

// Graphics.GameSpecific

extern const Info<bool> GFX_PERF_QUERIES_ENABLE;

// Android custom GPU drivers

extern const Info<std::string> GFX_DRIVER_LIB_NAME;

// Vertex loader

extern const Info<VertexLoaderType> GFX_VERTEX_LOADER_TYPE;

}  // namespace Config
