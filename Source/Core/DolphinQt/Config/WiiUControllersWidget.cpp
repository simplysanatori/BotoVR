// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "DolphinQt/Config/WiiUControllersWidget.h"

#include <QGridLayout>
#include <QGroupBox>
#include <QLabel>
#include <QVBoxLayout>

#include "Core/HW/WiiUPad.h"

#include "DolphinQt/Config/Mapping/MappingWindow.h"
#include "DolphinQt/QtUtils/NonDefaultQPushButton.h"

WiiUControllersWidget::WiiUControllersWidget(QWidget* parent) : QWidget(parent)
{
  auto* const box = new QGroupBox(tr("Wii U Controllers"));
  auto* const rows = new QGridLayout;
  rows->setVerticalSpacing(7);
  rows->setColumnStretch(0, 1);
  for (int port = 0; port < WiiUPads::COUNT; ++port)
  {
    auto* const configure = new NonDefaultQPushButton(tr("Configure"));
    rows->addWidget(new QLabel(port == 0 ? tr("GamePad") : tr("Pro Controller %1").arg(port)), port,
                    0);
    rows->addWidget(configure, port, 1);
    connect(configure, &QPushButton::clicked, this, [this, port] { OnConfigure(port); });
  }
  box->setLayout(rows);

  auto* const layout = new QVBoxLayout{this};
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setAlignment(Qt::AlignTop);
  layout->addWidget(box);
}

void WiiUControllersWidget::OnConfigure(int port)
{
  auto* const window = new MappingWindow(this, MappingWindow::Type::MAPPING_WIIU, port);
  window->setAttribute(Qt::WA_DeleteOnClose, true);
  window->setWindowModality(Qt::WindowModality::WindowModal);
  window->show();
}
