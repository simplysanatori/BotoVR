// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#ifdef ENABLE_VR

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace Common::VR
{
struct OpenXRPoseState
{
  bool valid = false;
  std::array<float, 3> position{};
  std::array<float, 4> orientation{0.0f, 0.0f, 0.0f, 1.0f};
};

// One eye's view as the headset renders it, relative to the head view pose (whose orientation is
// the left eye's): canted displays (PSVR2) turn the eyes outward.
struct OpenXREyeViewState
{
  bool valid = false;
  // The field of view's half-angles in radians from the eye's axis: left and down negative.
  float angle_left = 0.0f;
  float angle_right = 0.0f;
  float angle_up = 0.0f;
  float angle_down = 0.0f;
  // x, y, z, w relative to the head view pose's orientation.
  std::array<float, 4> orientation{0.0f, 0.0f, 0.0f, 1.0f};
};

struct OpenXRVelocityState
{
  bool linear_valid = false;
  bool angular_valid = false;
  std::array<float, 3> linear{};
  std::array<float, 3> angular{};
};

// Where the controller's aim ray intersects the VR virtual screen (the ortho 2D screen in
// immersive mode, or the flat panel quad in flat-screen mode). Computed by OpenXRManager on
// the frame thread with the exact same transform chain the renderer uses to place the screen,
// so u/v are an absolute "what the user is aiming at" — the Wii IR pointer maps to it 1:1.
struct OpenXRScreenHit
{
  bool valid = false;      // Aim ray hits the screen plane in front of the controller
  float u = 0.0f;          // -1..+1 across the screen width, +right (may exceed ±1 off-screen)
  float v = 0.0f;          // -1..+1 across the screen height, +up
  float distance_m = 0.0f; // Controller-to-screen distance along the aim ray, in meters
};

struct OpenXRControllerState
{
  bool connected = false;
  // Its aim is the mouse's (VideoCommon/VR/FrameUI/mouse.h).
  bool is_mouse = false;
  bool primary_button = false;
  bool secondary_button = false;
  bool frame_x_button = false;
  bool frame_y_button = false;
  bool menu_button = false;
  bool system_button = false;
  bool view_button = false;
  bool bumper_button = false;
  bool dpad_up = false;
  bool dpad_down = false;
  bool dpad_left = false;
  bool dpad_right = false;
  bool trigger_button = false;
  bool squeeze_button = false;
  bool thumbstick_button = false;
  float trigger_value = 0.0f;
  float squeeze_value = 0.0f;
  float squeeze_force = 0.0f;
  float thumbstick_x = 0.0f;
  float thumbstick_y = 0.0f;
  OpenXRPoseState aim_pose;
  // Aim pose at the input sample time (measured "now") instead of the predicted display time.
  // Pointing UIs ray-cast with it: prediction extrapolates fast wrist motion and sprays the ray.
  OpenXRPoseState pointer_pose;
  OpenXRPoseState grip_pose;
  OpenXRVelocityState grip_velocity;
  OpenXRScreenHit screen_hit;
  // The aim pose relative to the game camera, in meters (+X right, +Y up, -Z forward of the
  // camera): the same chain the Controller Anchor and the eyes use (recenter, camera height and
  // forward, Camera Anchor). Invalid in flat-screen mode, where there is no game view to match.
  OpenXRPoseState view_pose;
  // The same without the game camera's pitch that the VR view removes (a VR patch's camera pitch
  // source): relative to the camera's level frame. Equal to view_pose without a source.
  OpenXRPoseState level_view_pose;
  // The aim pose relative to the camera rig, in meters, before the Camera Anchor (rig axes: +X
  // right, +Y up, -Z forward, from the eyes' home position). view_pose is the latched anchor
  // times this: a VR patch that composes its own anchor uses it with that anchor, the one of the
  // game state it reads. Invalid in flat-screen mode.
  OpenXRPoseState rig_pose;
  // That pitch (radians, + up), 0 without a source: the virtual screen and the pointer are turned
  // up by it about the reference space's X axis.
  float screen_pitch = 0.0f;

  // What a controller at rest reads: buttons released, trigger and squeeze let go, the stick
  // centred and no motion. The poses are kept.
  void ReleaseControls()
  {
    primary_button = false;
    secondary_button = false;
    frame_x_button = false;
    frame_y_button = false;
    menu_button = false;
    system_button = false;
    view_button = false;
    bumper_button = false;
    dpad_up = false;
    dpad_down = false;
    dpad_left = false;
    dpad_right = false;
    trigger_button = false;
    squeeze_button = false;
    thumbstick_button = false;
    trigger_value = 0.0f;
    squeeze_value = 0.0f;
    squeeze_force = 0.0f;
    thumbstick_x = 0.0f;
    thumbstick_y = 0.0f;
    grip_velocity = {};
  }
};

struct OpenXRInputSnapshot
{
  std::array<OpenXRControllerState, 2> controllers{};
  OpenXRPoseState head_pose;  // HMD head orientation for IR pointer reference
  // The center of the eyes relative to the game camera, in meters, by the chain of
  // OpenXRControllerState::view_pose: where the eyes render from. Invalid in flat-screen mode.
  OpenXRPoseState head_view_pose;
  // The game units per meter the view poses were computed with (the Camera Anchor's own scale
  // while it holds the camera); 0 before any.
  float view_units_per_meter = 0.0f;
  // The center of the eyes relative to the camera rig (OpenXRControllerState::rig_pose).
  OpenXRPoseState head_rig_pose;
  // The left and right eyes' views (fields of view and orientations relative to head_view_pose).
  std::array<OpenXREyeViewState, 2> eye_views{};
  bool runtime_active = false;
  uint64_t generation = 0;
  std::array<std::string, 2> interaction_profiles;  // Active profile path per hand
  bool session_focused = false;
  // XrTime (nanoseconds) the poses/velocities were sampled at. Consumers differentiating
  // velocities should use deltas of this instead of wall-clock time. 0 when unavailable.
  int64_t sample_time_ns = 0;
};

// A gamepad beside the VR controllers, laid out as them by position (controllers: left, right).
struct GamepadState
{
  int id = 0;  // SDL's, while it is connected
  std::string name;
  // The real controller's where Steam says which is behind its pad.
  uint16_t vendor = 0;
  uint16_t product = 0;
  // One of Steam Input's pads (28de:11ff).
  bool steam_virtual = false;
  std::array<OpenXRControllerState, 2> controllers{};
};

struct OpenXRHapticsState
{
  std::array<float, 2> amplitude{};
  // One-shot haptic pulses (e.g. from VR patches), consumed by the XR pacing thread.
  std::array<float, 2> pulse_amplitude{};
  std::array<int64_t, 2> pulse_duration_ns{};
};

class OpenXRInputState final
{
public:
  static OpenXRInputSnapshot GetSnapshot()
  {
    std::lock_guard lk(s_state_mutex);
    return s_state;
  }

  static OpenXRInputSnapshot GetGameSnapshot() { return GetSnapshot(); }

  static void SetControllers(const std::array<OpenXRControllerState, 2>& controllers,
                             bool runtime_active,
                             const OpenXRPoseState& head_pose = {})
  {
    std::lock_guard lk(s_state_mutex);
    s_state.controllers = controllers;
    s_state.head_pose = head_pose;
    s_state.runtime_active = runtime_active;
    ++s_state.generation;
  }

  static void SetControllers(const std::array<OpenXRControllerState, 2>& controllers,
                             bool runtime_active,
                             const OpenXRPoseState& head_pose,
                             const std::array<std::string, 2>& profiles,
                             bool focused,
                             int64_t sample_time_ns = 0,
                             const OpenXRPoseState& head_view_pose = {},
                             float view_units_per_meter = 0.0f,
                             const OpenXRPoseState& head_rig_pose = {},
                             const std::array<OpenXREyeViewState, 2>& eye_views = {})
  {
    std::lock_guard lk(s_state_mutex);
    s_state.controllers = controllers;
    s_state.head_pose = head_pose;
    s_state.head_view_pose = head_view_pose;
    s_state.view_units_per_meter = view_units_per_meter;
    s_state.head_rig_pose = head_rig_pose;
    s_state.eye_views = eye_views;
    s_state.runtime_active = runtime_active;
    s_state.interaction_profiles = profiles;
    s_state.session_focused = focused;
    s_state.sample_time_ns = sample_time_ns;
    ++s_state.generation;
  }

  static void SetSessionFocused(bool focused)
  {
    std::lock_guard lk(s_state_mutex);
    if (s_state.session_focused == focused)
      return;

    s_state.session_focused = focused;
    ++s_state.generation;
  }

  // The input went away (another app or the runtime's dashboard has the focus): the controllers of
  // the last snapshot at rest, their poses kept. The sample time goes on, so that the Wii Remote
  // reads the frozen poses as still.
  static void ReleaseControllers(int64_t sample_time_ns)
  {
    std::lock_guard lk(s_state_mutex);
    for (OpenXRControllerState& controller : s_state.controllers)
      controller.ReleaseControls();
    if (sample_time_ns > 0)
      s_state.sample_time_ns = sample_time_ns;
    ++s_state.generation;
  }

  static std::string GetDiagnosticString()
  {
    std::lock_guard lk(s_state_mutex);
    std::string result;
    result += s_state.session_focused ? "Session: FOCUSED\n" : "Session: NOT FOCUSED\n";
    for (int i = 0; i < 2; ++i)
    {
      const char* hand = i == 0 ? "Left" : "Right";
      const auto& profile = s_state.interaction_profiles[i];
      result += std::string(hand) + " Profile: " +
                (profile.empty() ? "<none>" : profile) + "\n";
      result += std::string(hand) + ": " +
                (s_state.controllers[i].connected ? "Connected" : "Not connected") + "\n";
    }
    return result;
  }

  static void Reset()
  {
    std::lock_guard lk(s_state_mutex);
    s_state = {};
    s_haptics = {};
    {
      std::lock_guard gamepads(s_gamepad_mutex);
      s_playing_gamepads.clear();
      s_rumbling_gamepads.clear();
    }
    ++s_state.generation;
  }

  // The gamepads as the input devices read them, for the XR thread to merge into the controllers
  // (GamepadMerge.h). Older than half a second, nobody reads them any more: none.
  static void SetGamepads(std::vector<GamepadState> pads)
  {
    std::lock_guard lk(s_gamepad_mutex);
    s_gamepads = std::move(pads);
    s_gamepads_time = std::chrono::steady_clock::now();
  }

  static std::vector<GamepadState> GetGamepads()
  {
    std::lock_guard lk(s_gamepad_mutex);
    if (std::chrono::steady_clock::now() - s_gamepads_time > std::chrono::milliseconds(500))
      return {};
    return s_gamepads;
  }

  // The ones that play in the controllers of the snapshot (their ids).
  static void SetPlayingGamepads(std::vector<int> ids)
  {
    std::lock_guard lk(s_gamepad_mutex);
    s_playing_gamepads = std::move(ids);
  }

  static std::vector<int> GetPlayingGamepads()
  {
    std::lock_guard lk(s_gamepad_mutex);
    return s_playing_gamepads;
  }

  // Of those, the ones in the player's hands: they rumble.
  static void SetRumblingGamepads(std::vector<int> ids)
  {
    std::lock_guard lk(s_gamepad_mutex);
    s_rumbling_gamepads = std::move(ids);
  }

  static std::vector<int> GetRumblingGamepads()
  {
    std::lock_guard lk(s_gamepad_mutex);
    return s_rumbling_gamepads;
  }

  // The Wii Remote's Home button, pressed from the VR menu.
  static void PressHome()
  {
    s_home_until.store(std::chrono::steady_clock::now() + std::chrono::milliseconds(250));
  }
  static bool IsHomePressed() { return std::chrono::steady_clock::now() < s_home_until.load(); }

  static OpenXRHapticsState GetHaptics()
  {
    std::lock_guard lk(s_state_mutex);
    return s_haptics;
  }

  static void SetRumble(float amplitude)
  {
    SetRumble(amplitude, amplitude);
  }

  static void SetRumble(float left_amplitude, float right_amplitude)
  {
    std::lock_guard lk(s_state_mutex);
    s_haptics.amplitude[0] = Clamp01(left_amplitude);
    s_haptics.amplitude[1] = Clamp01(right_amplitude);
  }

  static void SetRumbleForHand(std::size_t hand_index, float amplitude)
  {
    if (hand_index >= s_haptics.amplitude.size())
      return;

    std::lock_guard lk(s_state_mutex);
    s_haptics.amplitude[hand_index] = Clamp01(amplitude);
  }

  // Queue a single short vibration on one hand, independent of game rumble.
  static void PulseHaptic(std::size_t hand_index, float amplitude, int64_t duration_ns)
  {
    if (hand_index >= s_haptics.pulse_amplitude.size())
      return;

    std::lock_guard lk(s_state_mutex);
    s_haptics.pulse_amplitude[hand_index] = Clamp01(amplitude);
    s_haptics.pulse_duration_ns[hand_index] = duration_ns;
  }

  // Returns the haptics state and clears the queued one-shot pulses.
  static OpenXRHapticsState TakeHaptics()
  {
    std::lock_guard lk(s_state_mutex);
    const OpenXRHapticsState haptics = s_haptics;
    s_haptics.pulse_amplitude = {};
    s_haptics.pulse_duration_ns = {};
    return haptics;
  }

private:
  static float Clamp01(float value)
  {
    if (value < 0.0f)
      return 0.0f;
    if (value > 1.0f)
      return 1.0f;
    return value;
  }

  static inline std::atomic<std::chrono::steady_clock::time_point> s_home_until{};
  static inline std::mutex s_state_mutex;
  static inline std::mutex s_gamepad_mutex;
  static inline std::vector<GamepadState> s_gamepads;
  static inline std::chrono::steady_clock::time_point s_gamepads_time{};
  static inline std::vector<int> s_playing_gamepads;
  static inline std::vector<int> s_rumbling_gamepads;
  static inline OpenXRInputSnapshot s_state{};
  static inline OpenXRHapticsState s_haptics{};
};
}  // namespace Common::VR

#endif  // ENABLE_VR
