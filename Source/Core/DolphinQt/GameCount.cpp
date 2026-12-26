// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "DolphinQt/GameCount.h"

#include <QFontMetrics>
#include <QLayout>
#include <QStatusBar>
#include <QTimer>

GameCount::GameCount(QWidget* const parent)
    : QStatusBar(parent), m_result_timer(new QTimer(this))
{
  m_result_timer->setSingleShot(true);
  m_result_timer->setInterval(6000);
  connect(m_result_timer, &QTimer::timeout, this, &GameCount::ShowCount);

  setSizeGripEnabled(false);
  QFontMetrics font_metrics(font());
  const int margin = font_metrics.height() / 5;
  layout()->setContentsMargins(margin, margin, margin, margin);
}

void GameCount::OnGameCountUpdated(const int total_games, const int visible_games)
{
  const int filtered_games = total_games - visible_games;

  if (filtered_games > 0)
  {
    m_count = tr("%1 game(s) in your collection (%2 visible, %3 filtered)")
                  .arg(total_games)
                  .arg(visible_games)
                  .arg(filtered_games);
  }
  else
  {
    m_count = tr("%1 game(s) in your collection").arg(total_games);
  }
  ShowCount();
}

void GameCount::ShowProgress(const QString& text)
{
  m_result_timer->stop();
  m_progress = text;
  showMessage(text);
}

void GameCount::ShowResult(const QString& text)
{
  m_progress.clear();
  showMessage(text);
  m_result_timer->start();
}

void GameCount::ShowCount()
{
  if (m_progress.isEmpty() && !m_result_timer->isActive())
    showMessage(m_count);
}
