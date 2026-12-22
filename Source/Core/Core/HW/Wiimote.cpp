// Copyright 2010 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/HW/Wiimote.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <limits>
#include <mutex>
#include <optional>

#include "Common/ChunkFile.h"
#include "Common/CommonTypes.h"
#include "Common/Config/Config.h"
#include "Common/Logging/Log.h"
#include "Common/MathUtil.h"
#include "Common/Matrix.h"
#ifdef ENABLE_VR
#include "Common/VR/OpenXRInputState.h"
#include "Core/Config/GraphicsSettings.h"
#include "Core/Config/SYSCONFSettings.h"
#include "Core/VRPatch/PatchInput.h"
#endif

#include "Core/Config/WiimoteSettings.h"
#include "Core/ConfigManager.h"
#include "Core/Core.h"
#include "Core/CoreTiming.h"
#include "Core/HW/SystemTimers.h"
#include "Core/HW/WiimoteEmu/Camera.h"
#include "Core/HW/WiimoteEmu/Dynamics.h"
#include "Core/HW/WiimoteEmu/WiimoteEmu.h"
#include "Core/HW/WiimoteReal/WiimoteReal.h"
#include "Core/IOS/IOS.h"
#include "Core/IOS/USB/Bluetooth/BTEmu.h"
#include "Core/IOS/USB/Bluetooth/WiimoteDevice.h"
#include "Core/Movie.h"
#include "Core/System.h"
#include "Core/VRWiiController.h"
#include "Core/WiiUtils.h"

#include "InputCommon/ControllerEmu/ControlGroup/ControlGroup.h"
#include "InputCommon/ControllerEmu/ControlGroup/Cursor.h"
#include "InputCommon/ControllerEmu/ControlGroup/Attachments.h"
#include "InputCommon/ControllerEmu/StickGate.h"
#include "InputCommon/InputConfig.h"

// Limit the amount of wiimote connect requests, when a button is pressed in disconnected state
static std::array<u8, MAX_BBMOTES> s_last_connect_request_counter;

namespace
{
static std::array<std::atomic<WiimoteSource>, MAX_BBMOTES> s_wiimote_sources;
static std::optional<Config::ConfigChangedCallbackID> s_config_callback_id = std::nullopt;

bool IsEmulatedSource(WiimoteSource source)
{
  return source == WiimoteSource::Emulated || source == WiimoteSource::OpenXR;
}

#ifdef ENABLE_VR
Common::Quaternion ToQuaternion(const std::array<float, 4>& quat)
{
  return {quat[3], quat[0], quat[1], quat[2]};
}

Common::Vec3 ToVec3(const std::array<float, 3>& vec)
{
  return {vec[0], vec[1], vec[2]};
}

// Up in the remote's body frame (Y along the pointing axis), with the pointing axis tilted at most
// max_tilt_rad out of the horizontal; the roll is kept.
Common::Vec3 LimitPointingTilt(const Common::Vec3& up, float max_tilt_rad)
{
  const float limit = std::sin(max_tilt_rad);
  if (std::abs(up.y) <= limit)
    return up;
  const float y = std::copysign(limit, up.y);
  const float side = std::hypot(up.x, up.z);
  if (side < 1e-6f)
    return {0.0f, y, std::cos(max_tilt_rad)};
  const float scale = std::cos(max_tilt_rad) / side;
  return {up.x * scale, y, up.z * scale};
}

struct OpenXRWiimoteState
{
  u64 generation = std::numeric_limits<u64>::max();
  Common::Vec3 acceleration{0.0f, 0.0f, float(MathUtil::GRAVITY_ACCELERATION)};
  // The aim at the input sample time in the Wii Remote's frames (device to world), and its
  // angular velocity about the MotionPlus axes since the previous snapshot.
  bool orientation_valid = false;
  Common::Quaternion orientation = Common::Quaternion::Identity();
  Common::Vec3 angular_velocity{};
  float ir_x = std::numeric_limits<float>::quiet_NaN();
  float ir_y = 0.0f;
  float ir_z = 0.0f;  // Forward/backward distance offset from NEUTRAL_DISTANCE, in meters
};

struct PublishedOpenXRInput
{
  std::mutex mutex;
  std::optional<Wiimote::OpenXRWiiRemoteInput> input;
};
std::array<PublishedOpenXRInput, MAX_BBMOTES> s_openxr_inputs;

void PublishOpenXRInput(unsigned int index, const OpenXRWiimoteState* state,
                        const Common::Vec3& angular_velocity = {})
{
  std::optional<Wiimote::OpenXRWiiRemoteInput> input;
  if (state)
  {
    input = Wiimote::OpenXRWiiRemoteInput{state->generation, state->acceleration, angular_velocity,
                                          state->ir_x,       state->ir_y,         state->ir_z};
  }
  std::lock_guard lock(s_openxr_inputs[index].mutex);
  s_openxr_inputs[index].input = input;
}

// The emulated pointer's geometry that puts the game's cursor where the aim meets the virtual
// screen (GFX_VR_POINTER_*, per game; see the IR group override below), in radians.
struct OpenXRPointerCalibration
{
  double total_yaw = 0.0;
  double total_pitch = 0.0;
  double bar_elevation = 0.0;
};

OpenXRPointerCalibration GetOpenXRPointerCalibration()
{
  constexpr double DEG_TO_RAD = MathUtil::TAU / 360;
  // The set for the Wii's sensor bar position, which the game read as it booted (a savestate
  // keeps the one of the session that saved it).
  const bool bar_on_top = Config::Get(Config::SYSCONF_SENSOR_BAR_POSITION) != 0;
  const float yaw = Config::Get(bar_on_top ? Config::GFX_VR_POINTER_TOP_YAW_RANGE :
                                             Config::GFX_VR_POINTER_BOTTOM_YAW_RANGE);
  const float pitch = Config::Get(bar_on_top ? Config::GFX_VR_POINTER_TOP_PITCH_RANGE :
                                               Config::GFX_VR_POINTER_BOTTOM_PITCH_RANGE);
  const float elevation = Config::Get(bar_on_top ? Config::GFX_VR_POINTER_TOP_BAR_ELEVATION :
                                                   Config::GFX_VR_POINTER_BOTTOM_BAR_ELEVATION);
  // The ranges an emulated remote can turn through with the sensor bar in its camera's view.
  return {std::clamp<double>(yaw, 5.0, 40.0) * DEG_TO_RAD,
          std::clamp<double>(pitch, 5.0, 30.0) * DEG_TO_RAD,
          std::clamp<double>(elevation, -15.0, 15.0) * DEG_TO_RAD};
}

// How far past the screen edge (in screen half-extents) the pointer stays tracked before
// the emulated IR camera "loses" it, matching real hardware: the wiimote camera FOV
// (42°x31.5°) extends well past the cursor's yaw and pitch range, so real dots survive to
// roughly these excursions.
constexpr float OPENXR_IR_HIDE_MARGIN_U = 1.9f;
constexpr float OPENXR_IR_HIDE_MARGIN_V = 1.5f;
// SetOpenXRPointerKeptOnScreen.
std::atomic<bool> s_openxr_pointer_kept_on_screen{false};
// While the aim is on the screen (or the pointer is kept on it), how far the remote's pointing
// axis may tilt up or down in its accelerometer. Games stop reading the pointer of a remote that
// points more than about 45 degrees up or down (measured by DolphinVR Redux: Metroid Prime 3
// follows at 45 and freezes at 50, Mario Kart Wii's cursor shows at 42 and is gone at 51). Aiming
// at the top of a large virtual screen reaches that with the motion pitch; a remote aimed at a TV
// never does.
constexpr float OPENXR_POINTER_MAX_TILT_DEG = 40.0f;
// An off-screen excursion must persist this long before the pointer is hidden. Runtime pose
// spikes during fast controller motion produce brief excursions; without the debounce every
// spike dropped IR tracking entirely.
constexpr s64 OPENXR_IR_HIDE_DELAY_NS = 100'000'000;
// Snapshots further apart than this (a stall, a hand switch) give no angular velocity.
constexpr float OPENXR_MAX_POSE_RATE_INTERVAL = 0.1f;
// Radians per second, above the emulated MotionPlus's fast range (2259 deg/s).
constexpr float OPENXR_MAX_POSE_ANGULAR_SPEED = 45.0f;
// The accelerometer and the gyroscope are differences of the controller samples over these
// windows (BuildOpenXRState). Per-frame polling (30-90 Hz) samples less often than either, so
// it differences consecutive samples as before; faster polling averages its noise.
constexpr s64 OPENXR_ACCEL_WINDOW_NS = 32'000'000;
constexpr s64 OPENXR_GYRO_WINDOW_NS = 16'000'000;
// How far in front of the grip position the emulated accelerometer sits, along the remote. A
// real Wii Remote's accelerometer is that far in front of the palm, so a swing flings it
// outward: the backward (centripetal) push during the swing and the sideways kick when it
// starts and stops, which MotionPlus games read as a swing with a direction.
constexpr float OPENXR_ACCELEROMETER_LEVER_M = 0.05f;

// The remote's orientation in the hand: the aim at the input sample time (the pointer pose, the
// frame the IR pointer uses) pitched nose-up by GFX_VR_WIIMOTE_MOTION_PITCH.
Common::Quaternion GetMotionOrientation(const Common::VR::OpenXRControllerState& controller,
                                        float pitch_degrees)
{
  const Common::VR::OpenXRPoseState& pose = controller.pointer_pose.valid ?
                                                controller.pointer_pose :
                                            controller.aim_pose.valid ? controller.aim_pose :
                                                                        controller.grip_pose;
  // Positive about the aim's +X (right) tilts its up axis backward: nose up.
  return (ToQuaternion(pose.orientation).Normalized() *
          Common::Quaternion::RotateX(pitch_degrees * float(MathUtil::TAU / 360)))
      .Normalized();
}

// dolphinXR Wii Remote Motion (GFX_VR_WIIMOTE_MOTION_MODEL): gyroscope from pose changes,
// accelerometer lever, fixed pointer range and a timed off-screen hide. Off: the motion of 0.9.1.
bool MotionModelOn()
{
  return Config::Get(Config::GFX_VR_WIIMOTE_MOTION_MODEL);
}

// Wii Remote Pitch only applies with dolphinXR Wii Remote Motion.
float MotionPitchDegrees()
{
  return MotionModelOn() ? Config::Get(Config::GFX_VR_WIIMOTE_MOTION_PITCH) : 0.0f;
}

// The motion of 0.9.1 (dolphinXR Wii Remote Motion off).
struct OpenXRVelocityHistory
{
  bool has_pose_sample = false;
  bool has_velocity_sample = false;
  Common::Vec3 previous_position{};
  Common::Vec3 previous_velocity{};
  s64 previous_time_ns = 0;
};

// An off-screen excursion must persist this many input snapshots (~100ms at 72-90Hz)
// before the pointer is hidden. Runtime pose spikes during fast controller motion produce
// brief excursions; without the debounce every spike dropped IR tracking entirely.
constexpr int OPENXR_IR_HIDE_DELAY_SNAPSHOTS = 9;

// Nanosecond timestamp used for velocity differentiation: the XR pose sample time when
// available (jitter-free), wall clock otherwise.
s64 OpenXRSampleTimeNs(const Common::VR::OpenXRInputSnapshot& snapshot)
{
  if (snapshot.sample_time_ns != 0)
    return snapshot.sample_time_ns;
  return std::chrono::duration_cast<std::chrono::nanoseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

OpenXRWiimoteState BuildOpenXRState091(const Common::VR::OpenXRControllerState& controller,
                                    OpenXRVelocityHistory* velocity_history, s64 sample_time_ns)
{
  OpenXRWiimoteState out;

  const bool has_grip_pose = controller.grip_pose.valid;
  const bool has_aim_pose = controller.aim_pose.valid;
  if (!has_grip_pose && !has_aim_pose)
    return out;

  // Use aim pose for the motion reference frame. The aim pose orientation determines how
  // world-space gravity maps to Wiimote-local accelerometer axes. Using grip would produce
  // wrong accel values because grip/aim can differ by 30-60 degrees on many controllers.
  const Common::Quaternion reference_orientation =
      (has_aim_pose ? ToQuaternion(controller.aim_pose.orientation) :
                      ToQuaternion(controller.grip_pose.orientation))
          .Normalized();
  const Common::Matrix33 world_to_local =
      Common::Matrix33::FromQuaternion(reference_orientation).Transposed();

  const auto get_matrix = [&world_to_local](int row, int col) {
    return world_to_local.data[row * 3 + col];
  };

  Common::Vec3 relative_acceleration{};
  const float dt =
      velocity_history->has_pose_sample ?
          float(sample_time_ns - velocity_history->previous_time_ns) * 1e-9f :
          0.0f;

  Common::Vec3 current_position{};
  std::optional<Common::Vec3> pose_velocity;
  if (has_grip_pose)
  {
    current_position = ToVec3(controller.grip_pose.position);
    if (velocity_history->has_pose_sample && dt > 0.001f)
      pose_velocity = (current_position - velocity_history->previous_position) / dt;
  }

  std::optional<Common::Vec3> current_velocity;
  if (controller.grip_velocity.linear_valid)
    current_velocity = ToVec3(controller.grip_velocity.linear);

  if (pose_velocity)
  {
    // Blend runtime velocity with pose-derived velocity to improve push/pull response on
    // runtimes that heavily smooth linear velocity.
    if (current_velocity)
      current_velocity = (*current_velocity + *pose_velocity) * 0.5f;
    else
      current_velocity = *pose_velocity;
  }

  if (current_velocity && velocity_history->has_velocity_sample && dt > 0.001f)
  {
    const Common::Vec3 world_accel = (*current_velocity - velocity_history->previous_velocity) / dt;
    relative_acceleration = world_to_local * world_accel;
  }

  if (has_grip_pose)
  {
    velocity_history->previous_position = current_position;
    velocity_history->previous_time_ns = sample_time_ns;
    velocity_history->has_pose_sample = true;
  }
  else
  {
    velocity_history->has_pose_sample = false;
    velocity_history->has_velocity_sample = false;
  }

  if (current_velocity)
  {
    velocity_history->previous_velocity = *current_velocity;
    velocity_history->has_velocity_sample = true;
  }
  else if (!velocity_history->has_pose_sample)
  {
    velocity_history->has_velocity_sample = false;
  }

  float gx = -get_matrix(0, 1);
  float gz = get_matrix(1, 1);
  float gy = get_matrix(2, 1);

  gx -= relative_acceleration.x / float(MathUtil::GRAVITY_ACCELERATION);
  gz += relative_acceleration.y / float(MathUtil::GRAVITY_ACCELERATION);
  gy += relative_acceleration.z / float(MathUtil::GRAVITY_ACCELERATION);

  out.acceleration = Common::Vec3(gx, gy, gz) * float(MathUtil::GRAVITY_ACCELERATION);

  if (controller.grip_velocity.angular_valid)
  {
    const Common::Vec3 world_angular_velocity = ToVec3(controller.grip_velocity.angular);
    const Common::Vec3 local_angular_velocity = world_to_local * world_angular_velocity;
    // Aim-local (X=right, Y=up, Z=back) to Dolphin's gyro convention
    // (+x = pitch down, +y = roll left, +z = yaw left), a proper rotation:
    // pitch up is +x in aim-local but -x for the wiimote.
    out.angular_velocity = Common::Vec3(-local_angular_velocity.x, local_angular_velocity.z,
                                        local_angular_velocity.y);
  }

  // IR pointer: absolute mapping from the aim ray's intersection with the virtual screen,
  // computed by OpenXRManager with the renderer's own screen placement. Aiming at a point
  // on the 2D screen puts the Wii pointer at that point — no reference capture, no
  // recentering. Raw values are stored here; the off-screen hide decision (margins +
  // debounce) lives in the override function, which keeps state across snapshots.
  const Common::VR::OpenXRScreenHit& hit = controller.screen_hit;
  if (hit.valid)
  {
    out.ir_x = hit.u;
    out.ir_y = hit.v;
    // Emulated sensor-bar distance: EmulatePoint uses NEUTRAL_DISTANCE(2m) + ir_z.
    // Feed the real controller-to-screen distance so leaning in/out changes the
    // virtual IR dot spacing physically. The band here only rejects nonsense (screen
    // behind the player, huge rooms) — EmulatePoint applies the Point group's Distance
    // Sensitivity around the resting distance and clamps to the emulated remote's range,
    // so this offset must keep headroom on both sides for that gain to have anywhere to go.
    out.ir_z = std::clamp(hit.distance_m, 0.1f, 8.0f) - 2.0f;
  }

  return out;
}

OpenXRWiimoteState BuildOpenXRState(const Common::VR::OpenXRControllerState& controller,
                                    Wiimote::OpenXRPoseHistory* history, s64 sample_time_ns,
                                    float motion_pitch_degrees)
{
  OpenXRWiimoteState out;

  const bool has_grip_pose = controller.grip_pose.valid;
  const bool has_aim_pose = controller.aim_pose.valid;
  if (!has_grip_pose && !has_aim_pose)
    return out;

  const Common::Quaternion reference_orientation =
      GetMotionOrientation(controller, motion_pitch_degrees);
  const Common::Matrix33 world_to_local =
      Common::Matrix33::FromQuaternion(reference_orientation).Transposed();

  const auto get_matrix = [&world_to_local](int row, int col) {
    return world_to_local.data[row * 3 + col];
  };

  Wiimote::OpenXRPoseSample sample;
  sample.time_ns = sample_time_ns;
  sample.orientation = Wiimote::OpenXRToWiimoteRotation(reference_orientation);
  if (has_grip_pose)
  {
    sample.has_position = true;
    sample.position = ToVec3(controller.grip_pose.position);
  }
  const auto seconds_since = [sample_time_ns](const Wiimote::OpenXRPoseSample& reference) {
    return float(sample_time_ns - reference.time_ns) * 1e-9f;
  };
  const auto usable = [&seconds_since](const Wiimote::OpenXRPoseSample* reference) {
    return reference && seconds_since(*reference) > 0.001f &&
           seconds_since(*reference) < OPENXR_MAX_POSE_RATE_INTERVAL;
  };

  // The gyroscope comes from the change of orientation over the gyroscope window, not from the
  // runtime's angular velocity, which some runtimes report in a controller-local frame rather than
  // reference space.
  out.orientation = sample.orientation;
  out.orientation_valid = true;
  const Wiimote::OpenXRPoseSample* const gyro_reference =
      history->FindOlderThan(sample_time_ns, OPENXR_GYRO_WINDOW_NS);
  Common::Vec3 angular_acceleration{};
  if (usable(gyro_reference))
  {
    const float dt = seconds_since(*gyro_reference);
    const Common::Vec3 angular_velocity =
        Wiimote::GetOpenXRBodyAngularVelocity(gyro_reference->orientation, sample.orientation, dt);
    if (angular_velocity.Length() < OPENXR_MAX_POSE_ANGULAR_SPEED)
    {
      out.angular_velocity = angular_velocity;
      angular_acceleration = (angular_velocity - gyro_reference->angular_velocity) / dt;
    }
  }
  sample.angular_velocity = out.angular_velocity;

  // The hand's own acceleration, from the grip velocity change over the accelerometer window.
  const Wiimote::OpenXRPoseSample* const accel_reference =
      history->FindOlderThan(sample_time_ns, OPENXR_ACCEL_WINDOW_NS);
  std::optional<Common::Vec3> velocity;
  if (controller.grip_velocity.linear_valid)
    velocity = ToVec3(controller.grip_velocity.linear);
  if (usable(accel_reference) && accel_reference->has_position && sample.has_position)
  {
    const Common::Vec3 pose_velocity =
        (sample.position - accel_reference->position) / seconds_since(*accel_reference);
    velocity = velocity ? (*velocity + pose_velocity) * 0.5f : pose_velocity;
  }
  if (velocity)
  {
    sample.has_velocity = true;
    sample.velocity = *velocity;
  }
  Common::Vec3 hand_body{};
  if (usable(accel_reference) && accel_reference->has_velocity && sample.has_velocity)
  {
    const Common::Vec3 world_accel =
        (sample.velocity - accel_reference->velocity) / seconds_since(*accel_reference);
    hand_body = accel_reference->orientation.Conjugate() *
                Common::Vec3(-world_accel.x, world_accel.z, world_accel.y);
  }

  // The accelerometer's own motion about the wrist, from the gyroscope: tangential kick and
  // centripetal push during a swing.
  const Common::Vec3 lever(0.0f, -OPENXR_ACCELEROMETER_LEVER_M, 0.0f);
  const Common::Vec3& w = out.angular_velocity;
  const Common::Vec3 swing_body = angular_acceleration.Cross(lever) + w.Cross(w.Cross(lever));

  // Gravity in the body frame, from the current orientation: world up in aim-local, mapped
  // with v -> (-x, z, y). While the virtual screen is turned up with the game camera's pitch, up
  // is turned with it: the remote's tilt is relative to the screen, like the pointer.
  const float up_y = std::cos(controller.screen_pitch);
  const float up_z = std::sin(controller.screen_pitch);
  const auto local_up = [&](int row) {
    return get_matrix(row, 1) * up_y + get_matrix(row, 2) * up_z;
  };
  Common::Vec3 gravity_body(-local_up(0), local_up(2), local_up(1));
  // The aim on the screen, as far past its edges as the pointer stays tracked.
  const Common::VR::OpenXRScreenHit& hit = controller.screen_hit;
  const bool aim_on_screen = hit.valid && std::abs(hit.u) <= OPENXR_IR_HIDE_MARGIN_U &&
                             std::abs(hit.v) <= OPENXR_IR_HIDE_MARGIN_V;
  if (aim_on_screen || s_openxr_pointer_kept_on_screen.load(std::memory_order_relaxed))
  {
    gravity_body =
        LimitPointingTilt(gravity_body, OPENXR_POINTER_MAX_TILT_DEG * float(MathUtil::TAU) / 360);
  }
  out.acceleration = gravity_body * float(MathUtil::GRAVITY_ACCELERATION) + hand_body + swing_body;
  history->Push(sample);

  // IR pointer: absolute mapping from the aim ray's intersection with the virtual screen,
  // computed by OpenXRManager with the renderer's own screen placement.
  if (hit.valid)
  {
    out.ir_x = hit.u;
    out.ir_y = hit.v;
    out.ir_z = std::clamp(hit.distance_m, 0.1f, 8.0f) - 2.0f;
  }

  return out;
}

// With the pointer on the controller's ray, the sticks are free: the right one is the Wii Remote's
// D-Pad (the left thumb is on the Nunchuk's stick), and so is the left one without an extension.
// Not with the other extensions: they have sticks of their own.
std::optional<ControlState> StickDPad(const Common::VR::OpenXRInputSnapshot& snapshot,
                                      bool left_stick_too, std::string_view direction,
                                      ControlState bound)
{
  if (bound > 0.5)
    return bound;

  constexpr float THRESHOLD = 0.5f;
  for (const std::size_t hand : {std::size_t(1), std::size_t(0)})
  {
    if (hand == 0 && !left_stick_too)
      continue;
    const auto& controller = snapshot.controllers[hand];
    const float x = controller.thumbstick_x;
    const float y = controller.thumbstick_y;
    // Diagonals need both axes well over: a push to one side with a little lean is one direction.
    const bool vertical = std::abs(y) > THRESHOLD && std::abs(y) > std::abs(x) * 0.5f;
    const bool horizontal = std::abs(x) > THRESHOLD && std::abs(x) > std::abs(y) * 0.5f;
    if ((direction == "Up" && vertical && y > 0) || (direction == "Down" && vertical && y < 0) ||
        (direction == "Left" && horizontal && x < 0) ||
        (direction == "Right" && horizontal && x > 0))
    {
      return 1.0;
    }
  }
  return bound;
}

WiimoteEmu::Wiimote* GetEmulated(unsigned int index)
{
  return static_cast<WiimoteEmu::Wiimote*>(::Wiimote::GetConfig()->GetController(index));
}

std::optional<ControlState> GetComponent(const Common::Vec3& vec, std::string_view control_name)
{
  if (control_name == ControllerEmu::ReshapableInput::X_INPUT_OVERRIDE)
    return vec.x;
  if (control_name == ControllerEmu::ReshapableInput::Y_INPUT_OVERRIDE)
    return vec.y;
  if (control_name == ControllerEmu::ReshapableInput::Z_INPUT_OVERRIDE)
    return vec.z;
  return std::nullopt;
}

// `attachment` is for an extension: it has its own sticks, and its own D-Pad.
ControllerEmu::InputOverrideFunction CreateOpenXRInputOverrideFunction(unsigned int wiimote_index,
                                                                       bool prefer_left_hand,
                                                                       bool attachment)
{
  OpenXRWiimoteState cached_state;
  Wiimote::OpenXRPoseHistory left_velocity_history;
  Wiimote::OpenXRPoseHistory right_velocity_history;
  // Sample time the pointer left the screen, 0 while it is on it.
  s64 offscreen_since_ns = 0;
  float held_ir_x = std::numeric_limits<float>::quiet_NaN();
  float held_ir_y = 0.0f;
  float held_ir_z = 0.0f;
  Wiimote::OpenXRGyroSteering gyro_steering;
  u64 gyro_ticks = 0;
  Common::Vec3 gyro{};
  // The motion of 0.9.1 (dolphinXR Wii Remote Motion off).
  bool motion_model = false;
  OpenXRVelocityHistory left_history_091;
  OpenXRVelocityHistory right_history_091;
  int offscreen_snapshots = 0;
  // Read with each controller sample: the settings change live (a game's profile).
  OpenXRPointerCalibration calibration = GetOpenXRPointerCalibration();

  return [wiimote_index, prefer_left_hand, attachment, cached_state, left_velocity_history,
          right_velocity_history, offscreen_since_ns, held_ir_x, held_ir_y, held_ir_z,
          gyro_steering, gyro_ticks, gyro, motion_model, left_history_091, right_history_091,
          offscreen_snapshots,
          calibration](std::string_view group_name, std::string_view control_name,
                       ControlState control_state) mutable -> std::optional<ControlState> {
    // Input held by VR patches wins; this override owns the remote, so it reads it here.
    if (const std::optional<ControlState> patch_input = VRPatch::PatchInput::Lookup(
            attachment ? VRPatch::PatchInput::Device::Attachment :
                         VRPatch::PatchInput::Device::Wiimote,
            wiimote_index, group_name, control_name))
    {
      return patch_input;
    }

    if (s_wiimote_sources[wiimote_index].load() != WiimoteSource::OpenXR)
      return std::nullopt;

    const Common::VR::OpenXRInputSnapshot snapshot =
        Common::VR::OpenXRInputState::GetGameSnapshot();
    if (!snapshot.runtime_active)
      return std::nullopt;

    if (cached_state.generation != snapshot.generation)
    {
      const auto& left = snapshot.controllers[0];
      const auto& right = snapshot.controllers[1];

      const auto right_valid = right.grip_pose.valid || right.aim_pose.valid;
      const auto left_valid = left.grip_pose.valid || left.aim_pose.valid;

      const s64 sample_time_ns = OpenXRSampleTimeNs(snapshot);
      motion_model = MotionModelOn();
      calibration = GetOpenXRPointerCalibration();
      if (!motion_model)
      {
        if (!prefer_left_hand && right_valid)
          cached_state = BuildOpenXRState091(right, &right_history_091, sample_time_ns);
        else if (left_valid)
          cached_state = BuildOpenXRState091(left, &left_history_091, sample_time_ns);
        else
          cached_state = {};

        // Off-screen debounce: a real wiimote's camera keeps tracking well past the screen
        // edge, and a runtime pose spike during fast motion must not drop the pointer.
        // Brief excursions keep reporting (the cursor pins at the screen edge, invalid-hit
        // blips hold the last good position); only a sustained one hides the pointer like
        // a real wiimote losing the sensor bar.
        const bool on_screen = !std::isnan(cached_state.ir_x) &&
                               std::abs(cached_state.ir_x) <= OPENXR_IR_HIDE_MARGIN_U &&
                               std::abs(cached_state.ir_y) <= OPENXR_IR_HIDE_MARGIN_V;
        if (on_screen)
        {
          offscreen_snapshots = 0;
          held_ir_x = cached_state.ir_x;
          held_ir_y = cached_state.ir_y;
          held_ir_z = cached_state.ir_z;
        }
        else if (++offscreen_snapshots < OPENXR_IR_HIDE_DELAY_SNAPSHOTS)
        {
          if (std::isnan(cached_state.ir_x))
          {
            cached_state.ir_x = held_ir_x;
            cached_state.ir_y = held_ir_y;
            cached_state.ir_z = held_ir_z;
          }
        }
        else
        {
          cached_state.ir_x = std::numeric_limits<float>::quiet_NaN();
          cached_state.ir_y = 0.0f;
          cached_state.ir_z = 0.0f;
        }
      }
      else
      {
        const float motion_pitch = MotionPitchDegrees();
        if (!prefer_left_hand && right_valid)
        {
          cached_state =
              BuildOpenXRState(right, &right_velocity_history, sample_time_ns, motion_pitch);
        }
        else if (left_valid)
        {
          cached_state = BuildOpenXRState(left, &left_velocity_history, sample_time_ns, motion_pitch);
        }
        else
        {
          cached_state = {};
        }

        // Kept on the screen: an aim past an edge pins the cursor at that edge, and a ray that
        // misses the screen's plane (or a lost controller) keeps the last position.
        if (s_openxr_pointer_kept_on_screen.load(std::memory_order_relaxed))
        {
          if (std::isnan(cached_state.ir_x) && !std::isnan(held_ir_x))
          {
            cached_state.ir_x = held_ir_x;
            cached_state.ir_y = held_ir_y;
            cached_state.ir_z = held_ir_z;
          }
          if (!std::isnan(cached_state.ir_x))
          {
            cached_state.ir_x = std::clamp(cached_state.ir_x, -1.0f, 1.0f);
            cached_state.ir_y = std::clamp(cached_state.ir_y, -1.0f, 1.0f);
          }
        }

        // Off-screen debounce: a real wiimote's camera keeps tracking well past the screen
        // edge, and a runtime pose spike during fast motion must not drop the pointer.
        const bool on_screen = !std::isnan(cached_state.ir_x) &&
                               std::abs(cached_state.ir_x) <= OPENXR_IR_HIDE_MARGIN_U &&
                               std::abs(cached_state.ir_y) <= OPENXR_IR_HIDE_MARGIN_V;
        if (on_screen)
        {
          offscreen_since_ns = 0;
          held_ir_x = cached_state.ir_x;
          held_ir_y = cached_state.ir_y;
          held_ir_z = cached_state.ir_z;
        }
        else
        {
          if (offscreen_since_ns == 0)
            offscreen_since_ns = sample_time_ns;
          if (sample_time_ns - offscreen_since_ns < OPENXR_IR_HIDE_DELAY_NS)
          {
            if (std::isnan(cached_state.ir_x))
            {
              cached_state.ir_x = held_ir_x;
              cached_state.ir_y = held_ir_y;
              cached_state.ir_z = held_ir_z;
            }
          }
          else
          {
            cached_state.ir_x = std::numeric_limits<float>::quiet_NaN();
            cached_state.ir_y = 0.0f;
            cached_state.ir_z = 0.0f;
          }
        }
      }

      cached_state.generation = snapshot.generation;
      if (!attachment)
        PublishOpenXRInput(wiimote_index, &cached_state,
                           motion_model ? gyro : cached_state.angular_velocity);
    }

    if (group_name == WiimoteEmu::Wiimote::DPAD_GROUP)
    {
      if (attachment)
        return std::nullopt;
      const auto extension = GetEmulated(wiimote_index)->GetActiveExtensionNumber();
      if (extension != WiimoteEmu::ExtensionNumber::NONE &&
          extension != WiimoteEmu::ExtensionNumber::NUNCHUK)
      {
        return std::nullopt;
      }
      return StickDPad(snapshot, extension == WiimoteEmu::ExtensionNumber::NONE, control_name,
                       control_state);
    }
    else if (group_name == WiimoteEmu::Wiimote::ACCELEROMETER_GROUP)
    {
      // As any motion input: turned as the Wii Remote is held, and with what Shake does.
      const WiimoteEmu::Wiimote* const wiimote = GetEmulated(wiimote_index);
      if (attachment)
      {
        return GetComponent(cached_state.acceleration + wiimote->GetNunchukButtonAcceleration(),
                            control_name);
      }
      return GetComponent(wiimote->GetOrientation() * cached_state.acceleration +
                              wiimote->GetButtonAcceleration(),
                          control_name);
    }
    else if (group_name == WiimoteEmu::Wiimote::GYROSCOPE_GROUP)
    {
      if (!motion_model)
      {
        return GetComponent(GetEmulated(wiimote_index)->GetOrientation() *
                                cached_state.angular_velocity,
                            control_name);
      }
      // One step per emulated update; its three axes are queried at the same tick.
      auto& system = Core::System::GetInstance();
      const u64 ticks = system.GetCoreTiming().GetTicks();
      if (ticks != gyro_ticks)
      {
        const double seconds =
            double(s64(ticks - gyro_ticks)) / double(system.GetSystemTimers().GetTicksPerSecond());
        gyro_ticks = ticks;
        if (cached_state.orientation_valid)
        {
          gyro =
              gyro_steering.Step(cached_state.orientation, cached_state.angular_velocity, seconds);
        }
        else
        {
          gyro_steering = {};
          gyro = cached_state.angular_velocity;
        }
        if (!attachment)
          PublishOpenXRInput(wiimote_index, &cached_state, gyro);
      }
      return GetComponent(GetEmulated(wiimote_index)->GetOrientation() * gyro, control_name);
    }
    else if (group_name == WiimoteEmu::Wiimote::IR_GROUP)
    {
      // The pointer mapping is absolute (aim ray vs. virtual screen) — there is no
      // reference to reset, so EmulatePoint's "Recenter" signal is a no-op.
      if (control_name == "Recenter")
        return std::nullopt;
      // The aim maps the game's screen 1:1 with the game's calibration: the yaw and pitch that span
      // its screen, and the sensor bar where the game expects it (GFX_VR_POINTER_*). Without
      // dolphinXR Wii Remote Motion, Point settings the player changed still give the range.
      if (control_name == ControllerEmu::Cursor::VERTICAL_OFFSET_OVERRIDE ||
          control_name == ControllerEmu::Cursor::VERTICAL_ANGLE_OVERRIDE ||
          control_name == ControllerEmu::Cursor::TOTAL_YAW_OVERRIDE ||
          control_name == ControllerEmu::Cursor::TOTAL_PITCH_OVERRIDE)
      {
        const auto* const point = static_cast<ControllerEmu::Cursor*>(
            GetEmulated(wiimote_index)->GetWiimoteGroup(WiimoteEmu::WiimoteGroup::Point));
        if (!motion_model && !point->HasDefaultGeometry())
          return std::nullopt;
      }
      if (control_name == ControllerEmu::Cursor::VERTICAL_OFFSET_OVERRIDE)
        return 0.0;
      if (control_name == ControllerEmu::Cursor::VERTICAL_ANGLE_OVERRIDE)
        return calibration.bar_elevation;
      if (control_name == ControllerEmu::Cursor::TOTAL_YAW_OVERRIDE)
        return calibration.total_yaw;
      if (control_name == ControllerEmu::Cursor::TOTAL_PITCH_OVERRIDE)
        return calibration.total_pitch;
      // NaN = pointer not on screen; the cursor hides like a real wiimote losing the bar.
      if (control_name == ControllerEmu::ReshapableInput::X_INPUT_OVERRIDE)
        return static_cast<double>(cached_state.ir_x);
      if (control_name == ControllerEmu::ReshapableInput::Y_INPUT_OVERRIDE)
        return static_cast<double>(cached_state.ir_y);
      if (control_name == ControllerEmu::ReshapableInput::Z_INPUT_OVERRIDE)
        return static_cast<double>(cached_state.ir_z);
    }

    return std::nullopt;
  };
}

// What UpdateOpenXRInputOverride last installed per remote. Config-changed callbacks call it on
// every config write (a dragged VR slider writes every frame), so it only reinstalls when the
// outcome changes: a reinstall resets the closures' velocity history and IR debounce.
struct OpenXROverrideInstall
{
  bool enabled = false;
  bool prefer_left_hand = false;
  const void* controller = nullptr;
};
std::array<OpenXROverrideInstall, MAX_BBMOTES> s_openxr_overrides{};

void UpdateOpenXRInputOverride(unsigned int index, WiimoteSource source)
{
  auto* wiimote =
      static_cast<WiimoteEmu::Wiimote*>(::Wiimote::GetConfig()->GetController(index));
  if (!wiimote)
    return;

  OpenXROverrideInstall& installed = s_openxr_overrides[index];
  const bool enable = source == WiimoteSource::OpenXR;
  // Boto VR has no handedness setting: the right controller is the Wii Remote.
  constexpr bool prefer_left_hand = false;
  if (enable == installed.enabled && wiimote == installed.controller &&
      (!enable ||
       (prefer_left_hand == installed.prefer_left_hand && wiimote->HasInputOverrideFunction())))
  {
    return;
  }
  if (!enable && !installed.enabled)
    return;

  // The CPU thread calls the override functions while holding the state lock; replacing a
  // std::function another thread is executing is undefined behavior.
  const auto state_lock = ControllerEmu::EmulatedController::GetStateLock();

  auto apply_to_attachments = [wiimote](const ControllerEmu::InputOverrideFunction& override_func) {
    auto* attachments_group = static_cast<ControllerEmu::Attachments*>(
        wiimote->GetWiimoteGroup(WiimoteEmu::WiimoteGroup::Attachments));
    if (!attachments_group)
      return;

    for (const auto& attachment : attachments_group->GetAttachmentList())
    {
      if (!attachment)
        continue;

      if (override_func)
        attachment->SetInputOverrideFunction(override_func);
      else
        attachment->ClearInputOverrideFunction();
    }
  };

  if (enable)
  {
    wiimote->SetInputOverrideFunction(
        CreateOpenXRInputOverrideFunction(index, prefer_left_hand, false));
    apply_to_attachments(CreateOpenXRInputOverrideFunction(index, !prefer_left_hand, true));
  }
  else
  {
    wiimote->ClearInputOverrideFunction();
    apply_to_attachments({});
  }
  PublishOpenXRInput(index, nullptr);
  installed = {enable, prefer_left_hand, wiimote};
}
#else
void UpdateOpenXRInputOverride(unsigned int, WiimoteSource)
{
}
#endif

WiimoteSource GetSource(unsigned int index)
{
  return s_wiimote_sources[index];
}

void OnSourceChanged(unsigned int index, WiimoteSource source)
{
  const WiimoteSource previous_source = s_wiimote_sources[index].exchange(source);

  if (previous_source == source)
  {
    // No change. Do nothing.
    UpdateOpenXRInputOverride(index, source);
    return;
  }

  UpdateOpenXRInputOverride(index, source);

  WiimoteReal::HandleWiimoteSourceChange(index);

  const Core::CPUThreadGuard guard(Core::System::GetInstance());
  WiimoteCommon::UpdateSource(index);
}

void RefreshConfig()
{
  for (int i = 0; i < MAX_BBMOTES; ++i)
    OnSourceChanged(i, Config::Get(Config::GetInfoForWiimoteSource(i)));
}

}  // namespace

namespace WiimoteCommon
{
void UpdateSource(unsigned int index)
{
  const auto bluetooth = WiiUtils::GetBluetoothEmuDevice();
  if (bluetooth == nullptr)
    return;

  bluetooth->AccessWiimoteByIndex(index)->SetSource(GetHIDWiimoteSource(index));
}

HIDWiimote* GetHIDWiimoteSource(unsigned int index)
{
  HIDWiimote* hid_source = nullptr;

  switch (GetSource(index))
  {
  case WiimoteSource::Emulated:
  case WiimoteSource::OpenXR:
    hid_source = static_cast<WiimoteEmu::Wiimote*>(::Wiimote::GetConfig()->GetController(index));
    break;

  case WiimoteSource::Real:
    hid_source = WiimoteReal::g_wiimotes[index].get();
    break;

  default:
    break;
  }

  return hid_source;
}

}  // namespace WiimoteCommon

namespace Wiimote
{
static InputConfig s_config(WIIMOTE_INI_NAME, _trans("Wii Remote"), "Wiimote", "Wiimote");

InputConfig* GetConfig()
{
  return &s_config;
}

#ifdef ENABLE_VR
bool IsOpenXRInputOverrideInstalled(unsigned int index)
{
  return index < MAX_BBMOTES && s_openxr_overrides[index].enabled;
}

void SetOpenXRPointerKeptOnScreen(bool keep)
{
  s_openxr_pointer_kept_on_screen.store(keep, std::memory_order_relaxed);
}
#endif

std::optional<OpenXRWiiRemoteState> GetOpenXRWiiRemoteState(unsigned int index)
{
#ifdef ENABLE_VR
  if (index >= MAX_WIIMOTES || s_wiimote_sources[index].load() != WiimoteSource::OpenXR)
    return std::nullopt;

  std::optional<OpenXRWiiRemoteState> state = GetOpenXRHandState(false);
  if (!state)
    state = GetOpenXRHandState(true);

  // The gyroscope comes from pose changes over time, which only the input override tracks
  // (dolphinXR Wii Remote Motion; otherwise it is the runtime's, as in 0.9.1).
  if (const auto input = GetOpenXRWiiRemoteInput(index); state && input && MotionModelOn())
  {
    state->angular_velocity = {input->angular_velocity.x, input->angular_velocity.y,
                               input->angular_velocity.z};
  }
  return state;
#else
  return std::nullopt;
#endif
}

#ifdef ENABLE_VR
Common::Quaternion OpenXRToWiimoteRotation(const Common::Quaternion& q)
{
  // BuildOpenXRState maps OpenXR vectors (X right, Y up, Z back) to the Wii Remote's with
  // v -> (-x, z, y). That basis change is a proper rotation, so the rotation keeps its angle and
  // its axis is mapped the same way.
  return Common::Quaternion(q.data.w, -q.data.x, q.data.z, q.data.y);
}

std::optional<OpenXRWiiRemotePose> GetOpenXRWiiRemotePose(unsigned int index)
{
  if (index >= MAX_WIIMOTES || s_wiimote_sources[index].load() != WiimoteSource::OpenXR)
    return std::nullopt;

  const Common::VR::OpenXRInputSnapshot snapshot = Common::VR::OpenXRInputState::GetSnapshot();
  if (!snapshot.runtime_active)
    return std::nullopt;

  constexpr bool prefer_left_hand = false;
  const auto is_valid = [](const Common::VR::OpenXRControllerState& controller) {
    return controller.grip_pose.valid || controller.aim_pose.valid;
  };
  bool left_hand;
  if (!prefer_left_hand && is_valid(snapshot.controllers[1]))
    left_hand = false;
  else if (is_valid(snapshot.controllers[0]))
    left_hand = true;
  else
    return std::nullopt;

  const Common::VR::OpenXRControllerState& controller = snapshot.controllers[left_hand ? 0 : 1];
  OpenXRWiiRemotePose out;
  out.orientation = OpenXRToWiimoteRotation(GetMotionOrientation(controller, MotionPitchDegrees()));
  out.screen_distance_valid = controller.screen_hit.valid;
  out.screen_distance_m = controller.screen_hit.distance_m;
  out.left_hand = left_hand;
  out.controller = controller;
  out.generation = snapshot.generation;
  out.sample_time_ns = snapshot.sample_time_ns;
  out.input_withheld = false;
  return out;
}

std::optional<OpenXRWiiRemoteInput> GetOpenXRWiiRemoteInput(unsigned int index)
{
  if (index >= MAX_WIIMOTES || s_wiimote_sources[index].load() != WiimoteSource::OpenXR)
    return std::nullopt;

  std::lock_guard lock(s_openxr_inputs[index].mutex);
  return s_openxr_inputs[index].input;
}

Common::Vec3 GetOpenXRBodyAngularVelocity(const Common::Quaternion& from,
                                          const Common::Quaternion& to, float seconds)
{
  // The rotation vector of from^-1 * to, by the shortest path.
  Common::Quaternion delta = from.Conjugate() * to;
  if (delta.data.w < 0)
    delta = Common::Quaternion(-delta.data.w, -delta.data.x, -delta.data.y, -delta.data.z);
  const Common::Vec3 axis(delta.data.x, delta.data.y, delta.data.z);
  const float sin_half = axis.Length();
  if (!(sin_half > 1e-7f) || !(seconds > 0))
    return {};
  const float angle = 2 * std::atan2(sin_half, delta.data.w);
  return axis * (angle / sin_half / seconds);
}

void OpenXRPoseHistory::Push(const OpenXRPoseSample& sample)
{
  samples[next] = sample;
  next = (next + 1) % CAPACITY;
  count = std::min(count + 1, CAPACITY);
}

void OpenXRPoseHistory::Clear()
{
  count = 0;
  next = 0;
}

const OpenXRPoseSample* OpenXRPoseHistory::FindOlderThan(s64 time_ns, s64 age_ns) const
{
  const OpenXRPoseSample* oldest = nullptr;
  // Newest first.
  for (size_t i = 0; i < count; ++i)
  {
    const OpenXRPoseSample& sample = samples[(next + CAPACITY - 1 - i) % CAPACITY];
    if (time_ns - sample.time_ns >= age_ns)
      return &sample;
    oldest = &sample;
  }
  if (oldest && time_ns - oldest->time_ns >= age_ns / 2)
    return oldest;
  return nullptr;
}

Common::Vec3 OpenXRGyroSteering::Step(const Common::Quaternion& pose, const Common::Vec3& pose_rate,
                                      double seconds)
{
  if (!valid || !(seconds > 0) || seconds > MAX_STEP_SECONDS)
  {
    valid = true;
    integrated = pose;
    rate = pose_rate;
    reports = 0;
    return rate;
  }

  // The game integrated the rate it was given over the time since the previous report.
  integrated =
      (integrated * WiimoteEmu::GetRotationFromGyroscope(rate * float(seconds))).Normalized();

  // In MotionPlus passthrough modes the game only receives every other report's rate. Changing
  // the rate every other report makes the game's integral match this one either way.
  if (++reports % 2 == 0)
  {
    Common::Vec3 correction = GetOpenXRBodyAngularVelocity(integrated, pose, STEERING_SECONDS);
    const float correction_speed = correction.Length();
    if (correction_speed > MAX_STEERING_SPEED)
      correction = correction * (MAX_STEERING_SPEED / correction_speed);
    rate = pose_rate + correction;
  }
  return rate;
}
#endif

std::optional<OpenXRWiiRemoteState> GetOpenXRHandState(bool left_hand)
{
#ifdef ENABLE_VR
  const Common::VR::OpenXRInputSnapshot snapshot = Common::VR::OpenXRInputState::GetGameSnapshot();
  if (!snapshot.runtime_active)
    return std::nullopt;

  const auto& controller = snapshot.controllers[left_hand ? 0 : 1];
  if (!controller.grip_pose.valid && !controller.aim_pose.valid)
    return std::nullopt;

  OpenXRWiimoteState state;
  if (MotionModelOn())
  {
    Wiimote::OpenXRPoseHistory throwaway_velocity_history;
    state = BuildOpenXRState(controller, &throwaway_velocity_history, OpenXRSampleTimeNs(snapshot),
                             MotionPitchDegrees());
  }
  else
  {
    OpenXRVelocityHistory throwaway_velocity_history;
    state = BuildOpenXRState091(controller, &throwaway_velocity_history,
                                OpenXRSampleTimeNs(snapshot));
  }

  OpenXRWiiRemoteState out;
  out.acceleration = {state.acceleration.x, state.acceleration.y, state.acceleration.z};
  out.angular_velocity = {state.angular_velocity.x, state.angular_velocity.y, state.angular_velocity.z};
  out.ir_x = state.ir_x;
  out.ir_y = state.ir_y;
  out.ir_visible = !std::isnan(state.ir_x);
  return out;
#else
  return std::nullopt;
#endif
}

ControllerEmu::ControlGroup* GetWiimoteGroup(int number, WiimoteEmu::WiimoteGroup group)
{
  return static_cast<WiimoteEmu::Wiimote*>(s_config.GetController(number))->GetWiimoteGroup(group);
}

ControllerEmu::ControlGroup* GetNunchukGroup(int number, WiimoteEmu::NunchukGroup group)
{
  return static_cast<WiimoteEmu::Wiimote*>(s_config.GetController(number))->GetNunchukGroup(group);
}

ControllerEmu::ControlGroup* GetClassicGroup(int number, WiimoteEmu::ClassicGroup group)
{
  return static_cast<WiimoteEmu::Wiimote*>(s_config.GetController(number))->GetClassicGroup(group);
}

ControllerEmu::ControlGroup* GetGuitarGroup(int number, WiimoteEmu::GuitarGroup group)
{
  return static_cast<WiimoteEmu::Wiimote*>(s_config.GetController(number))->GetGuitarGroup(group);
}

ControllerEmu::ControlGroup* GetDrumsGroup(int number, WiimoteEmu::DrumsGroup group)
{
  return static_cast<WiimoteEmu::Wiimote*>(s_config.GetController(number))->GetDrumsGroup(group);
}

ControllerEmu::ControlGroup* GetTurntableGroup(int number, WiimoteEmu::TurntableGroup group)
{
  return static_cast<WiimoteEmu::Wiimote*>(s_config.GetController(number))
      ->GetTurntableGroup(group);
}

ControllerEmu::ControlGroup* GetUDrawTabletGroup(int number, WiimoteEmu::UDrawTabletGroup group)
{
  return static_cast<WiimoteEmu::Wiimote*>(s_config.GetController(number))
      ->GetUDrawTabletGroup(group);
}

ControllerEmu::ControlGroup* GetDrawsomeTabletGroup(int number,
                                                    WiimoteEmu::DrawsomeTabletGroup group)
{
  return static_cast<WiimoteEmu::Wiimote*>(s_config.GetController(number))
      ->GetDrawsomeTabletGroup(group);
}

ControllerEmu::ControlGroup* GetTaTaConGroup(int number, WiimoteEmu::TaTaConGroup group)
{
  return static_cast<WiimoteEmu::Wiimote*>(s_config.GetController(number))->GetTaTaConGroup(group);
}

ControllerEmu::ControlGroup* GetShinkansenGroup(int number, WiimoteEmu::ShinkansenGroup group)
{
  return static_cast<WiimoteEmu::Wiimote*>(s_config.GetController(number))
      ->GetShinkansenGroup(group);
}

void Shutdown()
{
  s_config.UnregisterHotplugCallback();

  s_config.ClearControllers();
#ifdef ENABLE_VR
  s_openxr_overrides = {};
#endif

  WiimoteReal::Stop();

  if (s_config_callback_id)
  {
    Config::RemoveConfigChangedCallback(*s_config_callback_id);
    s_config_callback_id = std::nullopt;
  }
}

void Initialize(InitializeMode init_mode)
{
  if (s_config.ControllersNeedToBeCreated())
  {
    for (unsigned int i = WIIMOTE_CHAN_0; i < MAX_BBMOTES; ++i)
      s_config.CreateController<WiimoteEmu::Wiimote>(i);
  }

  s_config.RegisterHotplugCallback();
  s_config.SetOverrides(VRWiiController::LoadRemote, VRWiiController::SaveRemote);

  LoadConfig();

  if (!s_config_callback_id)
    s_config_callback_id = Config::AddConfigChangedCallback(RefreshConfig);
  RefreshConfig();

  WiimoteReal::Initialize(init_mode);

  // Reload Wiimotes with our settings
  auto& movie = Core::System::GetInstance().GetMovie();
  if (movie.IsMovieActive())
    movie.ChangeWiiPads();
}

void ResetAllWiimotes()
{
  for (int i = WIIMOTE_CHAN_0; i < MAX_BBMOTES; ++i)
    static_cast<WiimoteEmu::Wiimote*>(s_config.GetController(i))->Reset();
}

void LoadConfig()
{
  VRWiiController::LoadMapping();
  s_last_connect_request_counter.fill(0);
}

void GenerateDynamicInputTextures()
{
  s_config.GenerateControllerTextures();
}

void Resume()
{
  WiimoteReal::Resume();
}

void Pause()
{
  WiimoteReal::Pause();
}

void DoState(PointerWrap& p)
{
  for (int i = 0; i < MAX_BBMOTES; ++i)
  {
    const WiimoteSource source = GetSource(i);
    auto state_wiimote_source = u8(source);
    p.Do(state_wiimote_source);

    if (IsEmulatedSource(WiimoteSource(state_wiimote_source)))
    {
      // Sync complete state of emulated wiimotes.
      static_cast<WiimoteEmu::Wiimote*>(s_config.GetController(i))->DoState(p);
    }

    if (p.IsReadMode())
    {
      // If using a real wiimote or the save-state source does not match the current source,
      // then force a reconnection on load.
      if (source == WiimoteSource::Real || source != WiimoteSource(state_wiimote_source))
      {
        WiimoteCommon::UpdateSource(i);
        // It was connected when the state was made, and nothing would disconnect it.
        if (source == WiimoteSource::None)
        {
          if (const auto bluetooth = WiiUtils::GetBluetoothEmuDevice())
            bluetooth->AccessWiimoteByIndex(i)->Activate(false);
        }
      }
    }
  }
}

}  // namespace Wiimote
