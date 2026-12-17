// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// SPDX-License-Identifier: GPL-3.0-or-later

// One QApplication on Qt's offscreen platform for the Qt tests in the tests binary, made by the
// first test that needs it and kept to the end (Qt does not outlive static teardown).

#pragma once

#include <clocale>
#include <string>

#include <QApplication>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEvent>
#include <QPointF>
#include <QString>
#include <QThread>
#include <QWindow>

QT_BEGIN_NAMESPACE
// QtGui's synthetic input, as QtTest declares it (qtestmouse.h, qtestkeyboard.h).
Q_GUI_EXPORT void qt_handleMouseEvent(QWindow* window, const QPointF& local, const QPointF& global,
                                      Qt::MouseButtons state, Qt::MouseButton button,
                                      QEvent::Type type, Qt::KeyboardModifiers mods, int timestamp);
Q_GUI_EXPORT void qt_handleKeyEvent(QWindow* w, QEvent::Type t, int k, Qt::KeyboardModifiers mods,
                                    const QString& text, bool autorep, ushort count);
QT_END_NAMESPACE

namespace QtTestApp
{
inline QApplication& App()
{
  static int argc = 1;
  static char arg0[] = "tests";
  static char* argv[] = {arg0, nullptr};
  static QApplication* app = nullptr;
  if (!app)
    app = qobject_cast<QApplication*>(QApplication::instance());
  if (!app)
  {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    // QApplication sets the C locale from the environment; the other tests expect "C".
    const std::string locale = std::setlocale(LC_ALL, nullptr);
    app = new QApplication(argc, argv);
    std::setlocale(LC_ALL, locale.c_str());
  }
  return *app;
}

inline void Settle()
{
  for (int i = 0; i < 3; i++)
    QApplication::processEvents();
}

// Runs the event loop until `done` or `ms` have passed; returns `done()`.
template <typename F>
bool WaitFor(F done, int ms = 2000)
{
  QElapsedTimer timer;
  timer.start();
  while (!done() && timer.elapsed() < ms)
  {
    QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    QThread::msleep(2);
  }
  return done();
}

// Lets the event loop run for `ms`.
inline void Run(int ms)
{
  WaitFor([] { return false; }, ms);
}

// Made first in a fixture: the application before any widget.
struct AppFirst
{
  AppFirst() { App(); }
};
}  // namespace QtTestApp
