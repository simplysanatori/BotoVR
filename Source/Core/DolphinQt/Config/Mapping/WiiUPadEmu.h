// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "DolphinQt/Config/Mapping/MappingWidget.h"

// The Wii U GamePad (port 0) or a Pro Controller.
class WiiUPadEmu final : public MappingWidget
{
  Q_OBJECT
public:
  explicit WiiUPadEmu(MappingWindow* window);

  InputConfig* GetConfig() override;

private:
  void LoadSettings() override;
  void SaveSettings() override;
};
