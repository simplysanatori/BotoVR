// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "DolphinQt/Config/Mapping/WiiUPadEmu.h"

#include <QGridLayout>
#include <QGroupBox>

#include "Core/HW/WiiUPad.h"

#include "InputCommon/InputConfig.h"

WiiUPadEmu::WiiUPadEmu(MappingWindow* window) : MappingWidget(window)
{
  const int port = GetPort();
  auto* const layout = new QGridLayout{this};
  const auto add = [this, layout, port](const QString& name, WiiUPadGroup group, int row,
                                        int column, int rows = 1) {
    layout->addWidget(CreateGroupBox(name, WiiUPads::GetGroup(port, group)), row, column, rows, 1);
  };
  add(tr("Buttons"), WiiUPadGroup::Buttons, 0, 0, 2);
  add(tr("Left Stick"), WiiUPadGroup::LeftStick, 0, 1, 2);
  add(tr("Right Stick"), WiiUPadGroup::RightStick, 0, 2, 2);
  add(tr("D-Pad"), WiiUPadGroup::DPad, 0, 3);
  add(tr("Rumble"), WiiUPadGroup::Rumble, 1, 3);
  if (port == 0)
  {
    add(tr("Accelerometer"), WiiUPadGroup::Accelerometer, 0, 4);
    add(tr("Gyroscope"), WiiUPadGroup::Gyroscope, 1, 4);
  }
}

void WiiUPadEmu::LoadSettings()
{
  WiiUPads::LoadConfig();
}

void WiiUPadEmu::SaveSettings()
{
  WiiUPads::GetConfig()->SaveConfig();
}

InputConfig* WiiUPadEmu::GetConfig()
{
  return WiiUPads::GetConfig();
}
