// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QStatusBar>
#include <QString>

class QTimer;

class GameCount : public QStatusBar
{
  Q_OBJECT
public:
  explicit GameCount(QWidget* parent = nullptr);

  void OnGameCountUpdated(int total_games, int visible_games);
  // In place of the count: until the next one, or for a few seconds.
  void ShowProgress(const QString& text);
  void ShowResult(const QString& text);

private:
  void ShowCount();

  QString m_count;
  QString m_progress;
  QTimer* m_result_timer;
};
