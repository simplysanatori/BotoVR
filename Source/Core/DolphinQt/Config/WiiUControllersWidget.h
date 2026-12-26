// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QWidget>

class WiiUControllersWidget final : public QWidget
{
  Q_OBJECT
public:
  explicit WiiUControllersWidget(QWidget* parent);

private:
  void OnConfigure(int port);
};
