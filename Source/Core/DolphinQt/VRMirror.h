// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// SPDX-License-Identifier: GPL-3.0-or-later

// Boto VR's own Qt window as the VR home's panel, as Azahar VR's frame_mirror.h. While the VR home
// is on and no game runs, the main window (with its open menus, popups and dialogs composited where
// they are) is rendered into an image whenever it repaints (at most 30 times a second, and once a
// second for repaints Qt does not report), only while the VR side shows the panel
// (Common::VR::HomePanel::IsShown). The controller beam's hover, clicks, wheel and B (Escape) come
// back and are fed to Qt as if they were the mouse and keyboard (the way QTest does), so menus,
// double clicks, context menus and dialogs behave as on the desktop.
//
// In VR the other top-level windows (dialogs, menus) never map on the gamescope screen
// (DolphinQt/VROffscreen.h); the panel shows them. Under gamescope the main window is never hidden
// or unmapped (gamescope asserted when a window went away under it): in VR it is only made fully
// see-through (_NET_WM_WINDOW_OPACITY 0 on xcb, which gamescope skips), and opaque again after.
//
// Window Scale: Qt's scale factor, set from it at start (DolphinQt/Main.cpp), makes the window's
// text larger; the panel grows a little with it (Common/VR/HomePanelLayout.h).

#pragma once

#include <memory>
#include <mutex>
#include <vector>

#include <QElapsedTimer>
#include <QObject>
#include <QPointF>
#include <QPointer>
#include <QRect>
#include <QString>
#include <QTimer>

#include "Common/VR/HomePanel.h"

class QMainWindow;
class QWidget;
class QWindow;
struct VRMirrorInbox;

class VRMirror final : public QObject
{
public:
  // Mirrors `main` (GUI thread). `see_through`: the main window is made see-through while the VR
  // home is on (pass Host::IsGameMode(): under gamescope). Starts off.
  VRMirror(QMainWindow* main, bool see_through);
  ~VRMirror() override;

  // True: the VR home is on. The window goes see-through (see above), other top-level windows stay
  // off the screen, the panel's input is taken and the window is captured while the panel shows.
  // False: back to normal: opaque, windows may map again (one open now is closed), no input.
  void SetActive(bool vr_home);
  bool IsActive() const { return m_active; }

  // A game started (no capture while it runs) or stopped (capture again).
  void SetGameRunning(bool running);

  // True while images are made (active, no game, the panel shown).
  bool Capturing() const { return m_active && !m_game_running && m_shown; }

  // Window Scale as a factor (1 to 2) from QT_SCALE_FACTOR's value.
  static double WindowScaleFrom(const QString& qt_scale_factor);

protected:
  bool eventFilter(QObject* object, QEvent* event) override;

private:
  void Queue(const Common::VR::HomePanelEvent& e);  // VR thread
  void Drain();
  void Deliver(const Common::VR::HomePanelEvent& e);
  void Escape();
  void MarkDirty();
  void Capture();
  void PollShown();
  void Shown();
  void FitDialog(QWidget* dialog);
  void FitPopup(QWidget* popup);
  bool FilterVr(QObject* object, QEvent* event);
  void RefocusMain();
  void ApplyDragDistance();
  void SetSeeThrough(bool see_through);

  // The panel's area (global): the main window and any dialog over it.
  QRect Canvas() const;
  // Around the main window: top-level windows here belong on the panel.
  QRect Near() const;
  // Visible top-level windows other than the main window, bottom to top.
  std::vector<QWidget*> Stack() const;
  QWidget* WindowAt(const QPoint& global) const;
  // The title strip the mirror draws over a dialog (global), or empty for a window without one.
  QRect TitleStrip(const QWidget* w) const;
  // The close button in TitleStrip(w), or empty when the window has none.
  QRect CloseBox(const QWidget* w) const;
  // The window whose title strip is at `global` (topmost), or null.
  QWidget* StripAt(const QPoint& global) const;
  // True when the left click at `global` was for a title strip (it does not reach Qt).
  bool TitleStripClick(const Common::VR::HomePanelEvent& e, const QPointF& global);
  // B: Escape went to `target`; a window that is not a QDialog (which closes itself on Escape) and
  // is still open on the next turn of the event loop is closed.
  void CloseAfterEscape(QWidget* target);
  int Timestamp() const;

  QPointer<QMainWindow> m_main;
  const bool m_see_through;
  const double m_window_scale;
  bool m_active = false;
  bool m_game_running = false;
  bool m_shown = false;       // HomePanel::IsShown when last polled
  bool m_panel_live = false;  // Capturing() when Shown() last ran
  bool m_faded = false;
  bool m_capturing = false;  // rendering now (its paint events are not changes)
  int m_captures = 0;
  int m_published = 0;
  int m_last_cost_ms = 0;
  qint64 m_total_cost_ms = 0;
  QSize m_logged_size;
  QTimer m_capture_timer;  // single shot, at most every CAPTURE_MS
  QTimer m_refresh_timer;  // a capture once a second, for repaints Qt does not report
  QTimer m_shown_timer;    // HomePanel::IsShown has no signal: polled while active
  QElapsedTimer m_since_capture;
  std::shared_ptr<const Common::VR::HomePanelImage> m_last_image;
  int m_qt_drag_distance = -1;  // Qt's own start-drag distance

  std::vector<QPointer<QWidget>> m_raised;  // windows, the one shown or raised last at the end
  QPointer<QWidget> m_strip_press;  // the window whose close button the left button went down on
  bool m_strip_held = false;        // the left button went down on a title strip

  std::shared_ptr<VRMirrorInbox> m_inbox;
  // Input from the VR thread, delivered on the GUI thread (moves coalesced).
  std::mutex m_queue_mutex;
  std::vector<Common::VR::HomePanelEvent> m_queue;
  bool m_drain_queued = false;
  Qt::MouseButtons m_buttons;
  QPointer<QWidget> m_grab;        // the window a held button was pressed in
  QPointer<QWindow> m_pointer_in;  // the window the beam last entered
  QPointF m_last_global{-1.0, -1.0};
};
