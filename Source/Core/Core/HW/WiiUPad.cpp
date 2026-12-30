// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/HW/WiiUPad.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <memory>
#include <mutex>
#include <utility>

#include <boto/boto_wiiu.h>

#include "Common/Common.h"
#include "Common/MathUtil.h"
#include "Common/Matrix.h"
#include "Common/VR/GamepadMerge.h"

#include "Core/Config/GraphicsSettings.h"
#include "Core/HW/WiiUTouchpad.h"

#include "InputCommon/ControlReference/ControlReference.h"
#include "InputCommon/ControllerEmu/ControlGroup/AnalogStick.h"
#include "InputCommon/ControllerEmu/ControlGroup/Buttons.h"
#include "InputCommon/ControllerEmu/ControlGroup/ControlGroup.h"
#include "InputCommon/ControllerEmu/ControlGroup/IMUAccelerometer.h"
#include "InputCommon/ControllerEmu/ControlGroup/IMUGyroscope.h"
#include "InputCommon/ControllerEmu/StickGate.h"
#include "InputCommon/ControllerInterface/ControllerInterface.h"
#include "InputCommon/InputConfig.h"

namespace
{
constexpr std::array<const char*, 13> BUTTON_NAMES{"A",  "B", "X", "Y",    "L",  "R", "ZL",
                                                   "ZR", "+", "-", "HOME", "L3", "R3"};
constexpr std::array<u32, 13> BUTTON_BITS{
    BOTO_WIIU_A,    BOTO_WIIU_B,       BOTO_WIIU_X,      BOTO_WIIU_Y,    BOTO_WIIU_L,
    BOTO_WIIU_R,    BOTO_WIIU_ZL,      BOTO_WIIU_ZR,     BOTO_WIIU_PLUS, BOTO_WIIU_MINUS,
    BOTO_WIIU_HOME, BOTO_WIIU_STICK_L, BOTO_WIIU_STICK_R};
constexpr std::array<u32, 4> DPAD_BITS{BOTO_WIIU_UP, BOTO_WIIU_DOWN, BOTO_WIIU_LEFT,
                                       BOTO_WIIU_RIGHT};

InputConfig s_config("WiiUPad", _trans("Wii U Controller"), "WiiUPad", "WiiUPad");

WiiUPad* GetPad(int player)
{
  return static_cast<WiiUPad*>(s_config.GetController(player));
}

std::mutex s_touch_mutex;
WiiUPads::TouchOwner<static_cast<size_t>(WiiUPads::TouchFrom::Count)> s_touches;
std::optional<WiiUPads::TouchPoint> s_touchpad_dot;
std::optional<WiiUPads::TouchPoint> s_mouse_point;
std::chrono::steady_clock::time_point s_mouse_moved{};
std::atomic<bool> s_has_two_touchpads = false;
std::atomic<bool> s_mouse_owned = false;
// The CPU thread's.
WiiUPads::Touchpads s_touchpads;
int s_touchpad_device = -1;  // the last one touched
}  // namespace

WiiUPad::WiiUPad(const unsigned int index) : m_index(index)
{
  using Translatability = ControllerEmu::Translatability;

  groups.emplace_back(m_buttons = new ControllerEmu::Buttons(_trans("Buttons")));
  for (const char* const name : BUTTON_NAMES)
    m_buttons->AddInput(Translatability::DoNotTranslate, name);

  // The sticks go round: no notches.
  groups.emplace_back(
      m_left_stick = new ControllerEmu::AnalogStick(
          _trans("Left Stick"), std::make_unique<ControllerEmu::RoundStickGate>(1.0)));
  groups.emplace_back(
      m_right_stick = new ControllerEmu::AnalogStick(
          _trans("Right Stick"), std::make_unique<ControllerEmu::RoundStickGate>(1.0)));

  groups.emplace_back(m_dpad = new ControllerEmu::Buttons(_trans("D-Pad")));
  for (const char* const name : named_directions)
    m_dpad->AddInput(Translatability::Translate, name);

  if (m_index == 0)
  {
    groups.emplace_back(m_accelerometer = new ControllerEmu::IMUAccelerometer(
                            "IMUAccelerometer", _trans("Accelerometer")));
    groups.emplace_back(m_gyroscope =
                            new ControllerEmu::IMUGyroscope("IMUGyroscope", _trans("Gyroscope")));
  }

  groups.emplace_back(m_rumble = new ControllerEmu::ControlGroup(_trans("Rumble")));
  m_rumble->AddOutput(Translatability::Translate, _trans("Motor"));
}

std::string WiiUPad::GetName() const
{
  return std::string("WiiUPad") + char('1' + m_index);
}

InputConfig* WiiUPad::GetConfig() const
{
  return &s_config;
}

ControllerEmu::ControlGroup* WiiUPad::GetGroup(WiiUPadGroup group)
{
  switch (group)
  {
  case WiiUPadGroup::Buttons:
    return m_buttons;
  case WiiUPadGroup::LeftStick:
    return m_left_stick;
  case WiiUPadGroup::RightStick:
    return m_right_stick;
  case WiiUPadGroup::DPad:
    return m_dpad;
  case WiiUPadGroup::Accelerometer:
    return m_accelerometer;
  case WiiUPadGroup::Gyroscope:
    return m_gyroscope;
  case WiiUPadGroup::Rumble:
    return m_rumble;
  }
  return nullptr;
}

WiiUPadStatus WiiUPad::GetInput() const
{
  const auto lock = GetStateLock();
  WiiUPadStatus status;
  // The GamePad is a part of the console. A Pro Controller is there when it has a mapping and its
  // device is on.
  const auto is_bound = [](const auto& control) { return control->control_ref->BoundCount() > 0; };
  status.connected = m_index == 0 || (std::ranges::any_of(m_buttons->controls, is_bound) &&
                                      IsDefaultDeviceConnected());
  if (!status.connected)
    return status;

  m_buttons->GetState(&status.buttons, BUTTON_BITS.data());
  m_dpad->GetState(&status.buttons, DPAD_BITS.data());
  const auto left = m_left_stick->GetState();
  const auto right = m_right_stick->GetState();
  status.left_x = static_cast<float>(left.x);
  status.left_y = static_cast<float>(left.y);
  status.right_x = static_cast<float>(right.x);
  status.right_y = static_cast<float>(right.y);

  if (!m_accelerometer)
    return status;
  const auto accel = m_accelerometer->GetState();
  const auto gyro = m_gyroscope->GetState();
  if (accel && gyro)
  {
    // From a Wii Remote's directions (x left, y backwards; a turn's x is down) to SDL's.
    constexpr float g = static_cast<float>(MathUtil::GRAVITY_ACCELERATION);
    status.has_motion = true;
    status.accel = {-accel->x / g, accel->z / g, accel->y / g};
    status.gyro = {-gyro->x, gyro->z, gyro->y};
    return status;
  }
#ifdef ENABLE_VR
  // No motion of its own in the mapping: Motion Controls', as Azahar VR has it.
  const int source = Config::Get(Config::GFX_VR_MOTION_CONTROLS);
  if (source == 0)
    return status;
  const auto snapshot = Common::VR::OpenXRInputState::GetSnapshot();
  if (!snapshot.runtime_active)
    return status;
  if (std::exchange(m_motion_source, source) != source)
    m_hand_motion = {};
  // The mouse's ray in a controller's place does not turn the GamePad.
  if (source != 3 && snapshot.controllers[source == 2 ? 0 : 1].is_mouse)
  {
    m_hand_motion = {};
    return status;
  }
  const auto motion =
      source == 3 ?
          m_hand_motion.UpdateHead(snapshot.head_pose, snapshot.sample_time_ns) :
          m_hand_motion.Update(snapshot.controllers[source == 2 ? 0 : 1], snapshot.sample_time_ns);
  if (motion)
  {
    status.has_motion = true;
    status.gyro = motion->gyro;
    status.accel = motion->accel;
  }
#endif
  return status;
}

#ifdef ENABLE_VR
std::optional<WiiUPadHandMotion::Motion>
WiiUPadHandMotion::Update(const Common::VR::OpenXRControllerState& controller, s64 time_ns)
{
  if (!controller.aim_pose.valid)
  {
    *this = {};
    return std::nullopt;
  }
  if (m_motion && time_ns != 0 && time_ns == m_time_ns)
    return m_motion;

  const auto& q = controller.aim_pose.orientation;
  const Common::Matrix33 to_pad =
      Common::Matrix33::FromQuaternion(Common::Quaternion(q[3], q[0], q[1], q[2]).Normalized())
          .Transposed();
  const auto vec = [](const std::array<float, 3>& v) { return Common::Vec3(v[0], v[1], v[2]); };

  // At rest what holds it up: 1 g upwards.
  Common::Vec3 accel{0.0f, 1.0f, 0.0f};
  const auto& velocity = controller.grip_velocity;
  const float seconds = static_cast<float>(time_ns - m_time_ns) * 1e-9f;
  if (velocity.linear_valid && m_has_velocity && seconds > 0.001f && seconds < 0.1f)
  {
    accel += (vec(velocity.linear) - vec(m_velocity)) /
             (seconds * static_cast<float>(MathUtil::GRAVITY_ACCELERATION));
  }
  m_has_velocity = velocity.linear_valid;
  m_velocity = velocity.linear;
  m_time_ns = time_ns;

  const Common::Vec3 turn = velocity.angular_valid ? vec(velocity.angular) : Common::Vec3{};
  const Common::Vec3 gyro = to_pad * turn;
  accel = to_pad * accel;
  m_motion = Motion{.gyro = {gyro.x, gyro.y, gyro.z}, .accel = {accel.x, accel.y, accel.z}};
  return m_motion;
}

std::optional<WiiUPadHandMotion::Motion>
WiiUPadHandMotion::UpdateHead(const Common::VR::OpenXRPoseState& head, s64 time_ns)
{
  if (!head.valid)
  {
    *this = {};
    return std::nullopt;
  }
  if (m_motion && time_ns != 0 && time_ns == m_time_ns)
    return m_motion;

  const auto quat = [](const std::array<float, 4>& q) {
    return Common::Quaternion(q[3], q[0], q[1], q[2]).Normalized();
  };
  const Common::Quaternion now = quat(head.orientation);
  const float seconds = static_cast<float>(time_ns - m_time_ns) * 1e-9f;
  Common::Vec3 gyro{};
  if (m_has_head && seconds > 0.001f && seconds < 0.1f)
  {
    // The turn in the head's own axes, the short way round.
    const Common::Quaternion turn = quat(m_head).Conjugate() * now;
    const float w = turn.data.w < 0.0f ? -turn.data.w : turn.data.w;
    const float sign = turn.data.w < 0.0f ? -1.0f : 1.0f;
    const Common::Vec3 axis{turn.data.x * sign, turn.data.y * sign, turn.data.z * sign};
    const float length = axis.Length();
    if (length > 1e-6f)
      gyro = axis * (2.0f * std::atan2(length, w) / (length * seconds));
  }
  m_has_head = true;
  m_head = head.orientation;
  m_time_ns = time_ns;
  const Common::Vec3 accel =
      Common::Matrix33::FromQuaternion(now).Transposed() * Common::Vec3{0.0f, 1.0f, 0.0f};
  m_motion = Motion{.gyro = {gyro.x, gyro.y, gyro.z}, .accel = {accel.x, accel.y, accel.z}};
  return m_motion;
}
#endif

void WiiUPad::SetRumble(bool on)
{
  const auto lock = GetStateLock();
  m_rumble->controls[0]->control_ref->State(on ? 1.0 : 0.0);
}

void WiiUPad::LoadDefaults(const ControllerInterface& ciface)
{
  EmulatedController::LoadDefaults(ciface);
  // The other players' controllers are chosen by the player.
  if (m_index != 0)
    return;

#ifdef ENABLE_VR
  SetDefaultDevice("OpenXR/0/OpenXR Controller");
  // By position, as the GameCube pad's: A is the right button on a Nintendo controller. HOME has
  // none.
  constexpr std::array<const char*, 13> buttons{"`B`",
                                                "`A`",
                                                "`Y`",
                                                "`X`",
                                                "`Left Bumper`",
                                                "`Right Bumper`",
                                                "`Left Trigger`",
                                                "`Right Trigger`",
                                                "`Menu`",
                                                "`View`",
                                                "",
                                                "`Left Stick Click`",
                                                "`Right Stick Click`"};
  for (size_t i = 0; i < buttons.size(); ++i)
    m_buttons->SetControlExpression(static_cast<int>(i), buttons[i]);

  constexpr std::array<const char*, 4> directions{"Up", "Down", "Left", "Right"};
  for (size_t i = 0; i < directions.size(); ++i)
  {
    const int index = static_cast<int>(i);
    m_left_stick->SetControlExpression(index, std::string("`Left Stick ") + directions[i] + "`");
    m_right_stick->SetControlExpression(index, std::string("`Right Stick ") + directions[i] + "`");
    m_dpad->SetControlExpression(index, std::string("`D-Pad ") + directions[i] + "`");
  }
  m_left_stick->SetCalibrationData({1.0});
  m_right_stick->SetCalibrationData({1.0});
  m_rumble->SetControlExpression(0, "Motor");
#endif
}

namespace WiiUPads
{
InputConfig* GetConfig()
{
  return &s_config;
}

void Initialize()
{
  if (s_config.ControllersNeedToBeCreated())
  {
    for (unsigned int i = 0; i < COUNT; ++i)
      s_config.CreateController<WiiUPad>(i);
  }
  s_config.RegisterHotplugCallback();
  s_config.LoadConfig();
}

void Shutdown()
{
  s_config.UnregisterHotplugCallback();
  s_config.ClearControllers();
}

void LoadConfig()
{
  s_config.LoadConfig();
}

WiiUPadStatus GetStatus(int player)
{
  WiiUPadStatus status = GetPad(player)->GetInput();
  if (player == 0)
  {
    const std::lock_guard lock(s_touch_mutex);
    status.touch = s_touches.Get();
  }
  return status;
}

void SetTouch(TouchFrom from, const std::optional<std::array<float, 2>>& point)
{
  const std::lock_guard lock(s_touch_mutex);
  s_touches.Set(static_cast<size_t>(from), point);
}

// The gamepad whose touchpads are used: one that is touched now, else the last one that was, else
// the first (Azahar VR's rule).
static std::vector<Touchpad::Sample> PickTouchpads()
{
  std::vector<Touchpad::Sample> last, first;
  for (const auto& device : g_controller_interface.GetAllDevices())
  {
    std::vector<Touchpad::Sample> samples = device->GetTouchpads();
    if (samples.empty())
      continue;
    const auto hardware = device->GetHardwareId();
    const int id = hardware ? hardware->id : -1;
#ifdef ENABLE_VR
    if (hardware && Common::VR::ClassifyGamepad({.id = id,
                                                 .name = device->GetName(),
                                                 .vendor = hardware->vendor,
                                                 .product = hardware->product,
                                                 .steam_virtual = hardware->steam_virtual}) ==
                        Common::VR::GamepadKind::OwnControllers)
    {
      continue;
    }
#endif
    if (std::ranges::any_of(samples, [](const auto& s) { return s.contact || s.click; }))
    {
      s_touchpad_device = id;
      return samples;
    }
    if (id == s_touchpad_device)
      last = std::move(samples);
    else if (first.empty())
      first = std::move(samples);
  }
  return last.empty() ? first : last;
}

void UpdateTouchpads()
{
  std::vector<Touchpad::Sample> samples = PickTouchpads();
  s_has_two_touchpads = samples.size() > 1;
  if (!ControlReference::GetInputGate())
    samples.clear();
  const Touchpads::Settings settings{
      .mode = static_cast<TouchpadMode>(Config::Get(Config::GFX_VR_TOUCHPAD_TOUCH)),
      .left_mode = static_cast<TouchpadMode>(Config::Get(Config::GFX_VR_TOUCHPAD_TOUCH_LEFT)),
      .side = static_cast<TouchpadSide>(Config::Get(Config::GFX_VR_TOUCHPAD_SIDE)),
      .dot = static_cast<PointerDot>(Config::Get(Config::GFX_VR_POINTER_DOT)),
      .recentre = Config::Get(Config::GFX_VR_TOUCHPAD_RECENTRE)};
  // Swapped, the GamePad's is the Primary Screen, which is always shown.
  const bool shown = !Config::Get(Config::GFX_VR_HIDE_SECONDARY_SCREEN) ||
                     Config::Get(Config::GFX_VR_SWAP_SCREENS);
  const auto now = std::chrono::steady_clock::now().time_since_epoch();
  s_touchpads.Update(samples, shown, settings,
                     std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());

  const std::lock_guard lock(s_touch_mutex);
  constexpr auto right = static_cast<size_t>(TouchFrom::Touchpad);
  constexpr auto left = static_cast<size_t>(TouchFrom::LeftTouchpad);
  s_touches.Set(right, s_touchpads.Get(Touchpads::RIGHT).GetTouch());
  s_touches.Set(left, s_touchpads.Get(Touchpads::LEFT).GetTouch());
  if (!shown)
    s_touches.Set(static_cast<size_t>(TouchFrom::Mouse), std::nullopt);
  std::optional<Touchpads::Index> owner;
  if (s_touches.Owns(right))
    owner = Touchpads::RIGHT;
  else if (s_touches.Owns(left))
    owner = Touchpads::LEFT;
  else if (s_touches.Owns(static_cast<size_t>(TouchFrom::Mouse)))
    owner = Touchpads::MOUSE;
  std::optional<Touchpads::Mouse> mouse;
  if (s_mouse_point && shown)
  {
    mouse = {*s_mouse_point,
             std::chrono::steady_clock::now() - s_mouse_moved < std::chrono::seconds(2)};
  }
  // A beam has a dot of its own.
  s_touchpad_dot =
      s_touches.Get() && !owner ? std::nullopt : s_touchpads.GetDot(owner, mouse, settings.dot);
}

void ResetTouchpads()
{
  s_touchpads = {};
  s_touchpad_device = -1;
  s_has_two_touchpads = false;
  const std::lock_guard lock(s_touch_mutex);
  s_touches.Set(static_cast<size_t>(TouchFrom::Touchpad), std::nullopt);
  s_touches.Set(static_cast<size_t>(TouchFrom::LeftTouchpad), std::nullopt);
  s_touchpad_dot.reset();
  s_mouse_point.reset();
}

void SetMousePoint(const std::optional<std::array<float, 2>>& point)
{
  const std::lock_guard lock(s_touch_mutex);
  // The first time is not a move.
  if (point && s_mouse_point && *point != *s_mouse_point)
    s_mouse_moved = std::chrono::steady_clock::now();
  s_mouse_point = point;
}

void SetMouseOwned(bool owned)
{
  s_mouse_owned = owned;
}

bool IsMouseOwned()
{
  return s_mouse_owned;
}

std::optional<std::array<float, 2>> GetTouchpadDot()
{
  const std::lock_guard lock(s_touch_mutex);
  return s_touchpad_dot;
}

bool HasTwoTouchpads()
{
  return s_has_two_touchpads;
}

void SetRumble(int player, bool on)
{
  GetPad(player)->SetRumble(on);
}

ControllerEmu::ControlGroup* GetGroup(int player, WiiUPadGroup group)
{
  return GetPad(player)->GetGroup(group);
}
}  // namespace WiiUPads
