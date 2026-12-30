// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <optional>
#include <string>

#include "Common/CommonTypes.h"
#include "Common/VR/OpenXRInputState.h"

#include "InputCommon/ControllerEmu/ControllerEmu.h"

namespace ControllerEmu
{
class AnalogStick;
class Buttons;
class ControlGroup;
class IMUAccelerometer;
class IMUGyroscope;
}  // namespace ControllerEmu

enum class WiiUPadGroup
{
  Buttons,
  LeftStick,
  RightStick,
  DPad,
  Accelerometer,
  Gyroscope,
  Rumble,
};

struct WiiUPadStatus
{
  bool connected = false;
  u32 buttons = 0;  // BOTO_WIIU_A and so on
  float left_x = 0, left_y = 0, right_x = 0, right_y = 0;

  // Of the GamePad only, as BotoWiiUPad has it.
  bool has_motion = false;
  std::array<float, 3> gyro{};
  std::array<float, 3> accel{};
  // Its screen, 0 to 1 from the upper left.
  std::optional<std::array<float, 2>> touch;
};

#ifdef ENABLE_VR
// The GamePad's motion from a VR controller that is held as it points: flat and ahead is the
// GamePad flat, its upper edge ahead.
class WiiUPadHandMotion
{
public:
  struct Motion
  {
    std::array<float, 3> gyro{};
    std::array<float, 3> accel{};
  };
  // Each sample once; the same time again is the same motion.
  std::optional<Motion> Update(const Common::VR::OpenXRControllerState& controller, s64 time_ns);
  // The headset instead, which has no velocities: its turn since the last sample.
  std::optional<Motion> UpdateHead(const Common::VR::OpenXRPoseState& head, s64 time_ns);

private:
  std::optional<Motion> m_motion;
  std::array<float, 3> m_velocity{};
  std::array<float, 4> m_head{};
  bool m_has_head = false;
  s64 m_time_ns = 0;
  bool m_has_velocity = false;
};
#endif

// The Wii U GamePad (index 0), and the Pro Controllers of the players after it, which have the same
// buttons.
class WiiUPad final : public ControllerEmu::EmulatedController
{
public:
  explicit WiiUPad(unsigned int index);

  WiiUPadStatus GetInput() const;
  void SetRumble(bool on);

  std::string GetName() const override;
  InputConfig* GetConfig() const override;
  void LoadDefaults(const ControllerInterface& ciface) override;

  ControllerEmu::ControlGroup* GetGroup(WiiUPadGroup group);

private:
  ControllerEmu::Buttons* m_buttons;
  ControllerEmu::AnalogStick* m_left_stick;
  ControllerEmu::AnalogStick* m_right_stick;
  ControllerEmu::Buttons* m_dpad;
  ControllerEmu::IMUAccelerometer* m_accelerometer = nullptr;
  ControllerEmu::IMUGyroscope* m_gyroscope = nullptr;
  ControllerEmu::ControlGroup* m_rumble;

#ifdef ENABLE_VR
  mutable WiiUPadHandMotion m_hand_motion;
  mutable int m_motion_source = 0;  // GFX_VR_MOTION_CONTROLS
#endif

  const unsigned int m_index;
};

namespace WiiUPads
{
constexpr int COUNT = 5;  // the GamePad and four others

void Initialize();
void Shutdown();
void LoadConfig();
InputConfig* GetConfig();

WiiUPadStatus GetStatus(int player);
void SetRumble(int player, bool on);
ControllerEmu::ControlGroup* GetGroup(int player, WiiUPadGroup group);

// Where the GamePad's screen is touched, from a controller's beam or from the mouse. Any thread; it
// stays until the next call. The last one to begin goes first (WiiUTouchpad.h).
enum class TouchFrom
{
  Beam,
  Mouse,
  Touchpad,
  LeftTouchpad,
  Count,
};
void SetTouch(TouchFrom from, const std::optional<std::array<float, 2>>& point);

// Where the mouse points on it, in VR, where it has no pointer of its own. Any thread.
void SetMousePoint(const std::optional<std::array<float, 2>>& point);
// The headset reads the mouse itself (FrameUI/mouse_feed.h), so the window's is not for the game. Any
// thread.
void SetMouseOwned(bool owned);
bool IsMouseOwned();

// The gamepads' touchpads, after the input was updated. CPU thread.
void UpdateTouchpads();
void ResetTouchpads();
// Where one of them or the mouse points on the GamePad's screen, if that is to be shown. Any thread.
std::optional<std::array<float, 2>> GetTouchpadDot();
// The gamepad in use has a left and a right one. Any thread.
bool HasTwoTouchpads();
}  // namespace WiiUPads
