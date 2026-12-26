// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <optional>
#include <string>

#include "Common/CommonTypes.h"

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
// stays until the next call. The beam goes first.
enum class TouchFrom
{
  Beam,
  Mouse,
};
void SetTouch(TouchFrom from, const std::optional<std::array<float, 2>>& point);
}  // namespace WiiUPads
