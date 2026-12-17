// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// SPDX-License-Identifier: GPL-3.0-or-later

// The main window's menu bar still opens after message boxes, a modal progress dialog and VR / back
// round trips with windows kept off the screen (DolphinQt/VROffscreen.h), as Azahar VR's
// tests/frame_xr/offscreen_modal.cpp. Runs on Qt's offscreen platform; the filter below is
// VRMirror's rule, through the same functions.

#include <optional>

#include <QApplication>
#include <QDialog>
#include <QInputDialog>
#include <QListWidget>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPointer>
#include <QProgressDialog>
#include <QShortcut>
#include <QTimer>
#include <QWindow>

#include <gtest/gtest.h>

#include "DolphinQt/VROffscreen.h"
#include "QtTestApp.h"

using QtTestApp::Settle;

namespace
{
// VRMirror's part: windows off the screen while in VR, the stale modal check always.
struct Mirror : QObject
{
  QWidget* main = nullptr;
  bool vr = false;
  bool eventFilter(QObject* object, QEvent* event) override
  {
    auto* w = qobject_cast<QWidget*>(object);
    if (!w)
      return false;
    if (event->type() == QEvent::Hide && w != main && w->isWindow())
      VROffscreen::DropStaleModal(w);
    if (event->type() == QEvent::ShowToParent && w->isWindow())
      VROffscreen::OpenPopup(w);
    if (vr && (event->type() == QEvent::Polish || event->type() == QEvent::ShowToParent ||
               event->type() == QEvent::WinIdChange))
    {
      VROffscreen::Keep(w, main);
    }
    return false;
  }
  void SetVr(bool on)
  {
    vr = on;
    if (on)
    {
      for (QWidget* w : QApplication::topLevelWidgets())
        VROffscreen::Keep(w, main);
    }
    else
    {
      VROffscreen::Release(main, this);
    }
  }
};

struct Fixture
{
  QtTestApp::AppFirst app_first;
  QMainWindow window;
  QMenu* file = nullptr;
  QListWidget* list = nullptr;
  int double_clicks = 0;
  int clock_ms = 1000;
  QPointer<QWindow> pointer_in;
  Mirror mirror;

  Fixture()
  {
    file = window.menuBar()->addMenu(QStringLiteral("File"));
    file->addAction(QStringLiteral("Open"));
    list = new QListWidget;
    list->addItem(QStringLiteral("Wind Waker"));
    QObject::connect(list, &QListWidget::itemDoubleClicked, [this] { double_clicks++; });
    window.setCentralWidget(list);
    window.resize(780, 560);
    window.show();
    mirror.main = &window;
    qApp->installEventFilter(&mirror);
  }
  ~Fixture()
  {
    mirror.SetVr(false);
    Settle();
    qApp->removeEventFilter(&mirror);
  }

  void Click(QPoint local, int times)
  {
    QWindow* win = window.windowHandle();
    const QPointF global = window.mapToGlobal(QPointF(local));
    clock_ms += 2000;  // (never a double click with the click before)
    for (int i = 0; i < times; i++)
    {
      qt_handleMouseEvent(win, local, global, Qt::LeftButton, Qt::LeftButton,
                          QEvent::MouseButtonPress, Qt::NoModifier, clock_ms + i * 40);
      qt_handleMouseEvent(win, local, global, Qt::NoButton, Qt::LeftButton,
                          QEvent::MouseButtonRelease, Qt::NoModifier, clock_ms + 10 + i * 40);
    }
  }
  bool MenuOpens()
  {
    const QRect r = window.menuBar()->actionGeometry(file->menuAction());
    Click(window.menuBar()->mapTo(&window, r.center()), 1);
    const bool open = file->isVisible();
    file->hide();
    return open;
  }
  bool ListTakesDoubleClick()
  {
    const int before = double_clicks;
    Click(list->viewport()->mapTo(&window, list->visualItemRect(list->item(0)).center()), 2);
    return double_clicks == before + 1;
  }

  // The mirror's way: every mouse event goes to the open popup's window, else the main window.
  void Mouse(QPoint global, QEvent::Type type, Qt::MouseButton button)
  {
    QWidget* target = QApplication::activePopupWidget();
    if (!target)
      target = &window;
    const Qt::MouseButtons state =
        type == QEvent::MouseButtonPress ? Qt::MouseButtons(button) : Qt::MouseButtons();
    const QPointF local(global - target->geometry().topLeft());
    VROffscreen::PointerIn(pointer_in, target->windowHandle(), local, QPointF(global));
    qt_handleMouseEvent(target->windowHandle(), local, QPointF(global), state,
                        type == QEvent::MouseMove ? Qt::NoButton : button, type, Qt::NoModifier,
                        clock_ms += 300);
  }
  void ClickAt(QPoint global, Qt::MouseButton button = Qt::LeftButton)
  {
    Mouse(global, QEvent::MouseMove, Qt::NoButton);
    Mouse(global, QEvent::MouseButtonPress, button);
    Mouse(global, QEvent::MouseButtonRelease, button);
    Settle();
  }
};

// Closes the next modal window once the event loop runs it (the beam's click on OK).
void AcceptNextModal()
{
  QTimer::singleShot(0, [] {
    if (auto* d = qobject_cast<QDialog*>(QApplication::activeModalWidget()))
      d->accept();
  });
}

void EscapeToPopup()
{
  QWidget* target = QApplication::activePopupWidget();
  ASSERT_NE(target, nullptr);
  const QString esc(QChar(0x1b));
  qt_handleKeyEvent(target->windowHandle(), QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier, esc,
                    false, 1);
  qt_handleKeyEvent(target->windowHandle(), QEvent::KeyRelease, Qt::Key_Escape, Qt::NoModifier, esc,
                    false, 1);
}

int VisiblePopups()
{
  int n = 0;
  for (QWidget* w : QApplication::topLevelWidgets())
    n += w->windowType() == Qt::Popup && w->isVisible();
  return n;
}
}  // namespace

TEST(VROffscreen, TransientWindows)
{
  Fixture f;
  QDialog dialog(&f.window);
  EXPECT_TRUE(VROffscreen::Transient(&dialog, &f.window));
  EXPECT_FALSE(VROffscreen::Transient(&f.window, &f.window));
  EXPECT_FALSE(VROffscreen::Transient(f.list, &f.window));  // not a window
  EXPECT_TRUE(VROffscreen::Keep(&dialog, &f.window));
  EXPECT_TRUE(dialog.testAttribute(Qt::WA_DontShowOnScreen));
  // Release: a hidden window may map again.
  VROffscreen::Release(&f.window, &f.mirror);
  EXPECT_FALSE(dialog.testAttribute(Qt::WA_DontShowOnScreen));
}

TEST(VROffscreen, MessageBoxInVrLeavesTheMenuBarUsable)
{
  Fixture f;
  f.mirror.SetVr(true);
  ASSERT_TRUE(f.MenuOpens());
  AcceptNextModal();
  QMessageBox::information(&f.window, QStringLiteral("Wind Waker"), QStringLiteral("Saved"));
  Settle();
  EXPECT_EQ(QApplication::activeModalWidget(), nullptr);
  EXPECT_TRUE(f.MenuOpens());
  EXPECT_TRUE(f.ListTakesDoubleClick());
}

TEST(VROffscreen, DialogsThenVrRoundTrips)
{
  Fixture f;
  f.mirror.SetVr(true);
  // A choice, a window-modal progress dialog closed by the code, a persistent message box, a
  // static one.
  AcceptNextModal();
  QInputDialog::getItem(&f.window, QStringLiteral("Language"), QStringLiteral("Language"),
                        {QStringLiteral("English")}, 0, false);
  auto* progress = new QProgressDialog(QStringLiteral("Downloading"), QStringLiteral("Cancel"), 0,
                                       1000, &f.window);
  progress->setWindowModality(Qt::WindowModal);
  progress->setMinimumDuration(0);
  progress->setValue(1);
  Settle();
  progress->hide();
  progress->deleteLater();
  QMessageBox box(QMessageBox::Information, QStringLiteral("Wind Waker"), QStringLiteral("Done"),
                  QMessageBox::Ok, &f.window);
  AcceptNextModal();
  box.exec();
  AcceptNextModal();
  QMessageBox::warning(&f.window, QStringLiteral("Wind Waker"), QStringLiteral("Cancelled"));
  Settle();
  EXPECT_FALSE(VROffscreen::OnModalList(&box));
  EXPECT_EQ(QApplication::activeModalWidget(), nullptr);
  EXPECT_TRUE(f.MenuOpens());

  for (int i = 0; i < 4; i++)
  {
    // A message box open when VR ends is closed.
    QPointer<QMessageBox> open = new QMessageBox(QMessageBox::Question, QStringLiteral("Stop"),
                                                 QStringLiteral("Stop the game?"),
                                                 QMessageBox::Yes | QMessageBox::No, &f.window);
    open->setAttribute(Qt::WA_DeleteOnClose);
    open->setWindowModality(Qt::ApplicationModal);
    open->show();
    Settle();
    EXPECT_TRUE(open->testAttribute(Qt::WA_DontShowOnScreen));
    f.mirror.SetVr(false);
    Settle();
    EXPECT_TRUE(!open || !open->isVisible());
    EXPECT_EQ(QApplication::activeModalWidget(), nullptr);
    EXPECT_TRUE(f.MenuOpens());
    f.mirror.SetVr(true);
    Settle();
    AcceptNextModal();
    QMessageBox::information(&f.window, QStringLiteral("Round Trip"), QString::number(i));
    Settle();
    EXPECT_EQ(QApplication::activeModalWidget(), nullptr);
    EXPECT_TRUE(f.MenuOpens());
    EXPECT_TRUE(f.ListTakesDoubleClick());
  }
}

// Menus kept off the screen in VR are Qt's open popups, so the beam's click outside or B (Escape)
// closes them, a click on an item runs it, a second right click does not stack a second menu, and
// none is left over once the panel hides (CloseAllPopups).
TEST(VROffscreen, PopupsOffTheScreenAreQtsOpenPopups)
{
  Fixture f;
  f.mirror.SetVr(true);
  const QPoint list_at = f.list->viewport()->mapToGlobal(QPoint(40, 10));
  const QPoint away = f.window.mapToGlobal(QPoint(700, 500));

  QMenu context;
  int favorites = 0;
  QObject::connect(context.addAction(QStringLiteral("Favorite")), &QAction::triggered,
                   [&] { favorites++; });
  context.addAction(QStringLiteral("Properties"));

  // A right click's menu: open for Qt, off the screen.
  context.popup(list_at);
  Settle();
  ASSERT_TRUE(context.isVisible());
  EXPECT_TRUE(context.testAttribute(Qt::WA_DontShowOnScreen));
  EXPECT_EQ(QApplication::activePopupWidget(), &context);
  EXPECT_TRUE(VROffscreen::OnPopupList(&context));

  // A click away closes it.
  f.ClickAt(away);
  EXPECT_FALSE(context.isVisible());
  EXPECT_EQ(QApplication::activePopupWidget(), nullptr);
  EXPECT_FALSE(VROffscreen::OnPopupList(&context));

  // B (Escape) closes it.
  context.popup(list_at);
  Settle();
  ASSERT_EQ(QApplication::activePopupWidget(), &context);
  EscapeToPopup();
  Settle();
  EXPECT_FALSE(context.isVisible());
  EXPECT_EQ(QApplication::activePopupWidget(), nullptr);

  // A click on an item runs it and closes the menu.
  context.popup(list_at);
  Settle();
  const QRect item = context.actionGeometry(context.actions().at(0));
  const QPoint on_item = context.mapToGlobal(item.center() + QPoint(30, 0));
  f.Mouse(on_item + QPoint(-20, 0), QEvent::MouseMove, Qt::NoButton);
  f.ClickAt(on_item);
  EXPECT_EQ(favorites, 1);
  EXPECT_FALSE(context.isVisible());
  EXPECT_EQ(QApplication::activePopupWidget(), nullptr);

  // The list's own right click menu: it opens again after Escape closed it.
  int menus = 0;
  f.list->setContextMenuPolicy(Qt::CustomContextMenu);
  QObject::connect(f.list, &QWidget::customContextMenuRequested, [&](const QPoint& at) {
    menus++;
    context.popup(f.list->viewport()->mapToGlobal(at));
  });
  f.ClickAt(list_at, Qt::RightButton);
  ASSERT_EQ(menus, 1);
  EXPECT_EQ(QApplication::activePopupWidget(), &context);
  EscapeToPopup();
  Settle();
  EXPECT_EQ(QApplication::activePopupWidget(), nullptr);
  f.ClickAt(list_at, Qt::RightButton);
  EXPECT_EQ(menus, 2);
  EXPECT_EQ(QApplication::activePopupWidget(), &context);
  EscapeToPopup();
  Settle();
  f.list->setContextMenuPolicy(Qt::DefaultContextMenu);

  // A second right click while one is open closes it first: never two menus at once.
  context.popup(list_at);
  Settle();
  f.ClickAt(away, Qt::RightButton);
  EXPECT_EQ(VisiblePopups(), 0);

  // Left open when the panel hides: closed, none left over, list usable.
  context.popup(list_at);
  QMenu sub;
  sub.addAction(QStringLiteral("Open"));
  sub.popup(list_at + QPoint(100, 0));
  Settle();
  EXPECT_EQ(VisiblePopups(), 2);
  EXPECT_GE(VROffscreen::CloseAllPopups(), 2);
  Settle();
  EXPECT_EQ(VisiblePopups(), 0);
  EXPECT_EQ(QApplication::activePopupWidget(), nullptr);
  EXPECT_TRUE(f.MenuOpens());
  EXPECT_TRUE(f.ListTakesDoubleClick());
}

// B (Escape) closes a window that is not modal although an application-wide shortcut on Esc would
// take the key, and the shortcut works again after.
TEST(VROffscreen, EscapeReachesANonModalWindowPastAnEscShortcut)
{
  Fixture f;
  f.mirror.SetVr(true);
  int exits = 0;
  auto* esc_shortcut = new QShortcut(QKeySequence(Qt::Key_Escape), &f.window, nullptr, nullptr,
                                     Qt::ApplicationShortcut);
  QObject::connect(esc_shortcut, &QShortcut::activated, [&] { exits++; });

  QDialog room(&f.window, Qt::WindowTitleHint | Qt::WindowCloseButtonHint);
  room.setWindowTitle(QStringLiteral("Room"));
  room.resize(400, 200);
  const auto escape = [&](bool paused) {
    std::optional<VROffscreen::EscapeShortcutsPaused> pause;
    if (paused)
      pause.emplace(&f.window);
    const QString esc(QChar(0x1b));
    qt_handleKeyEvent(room.windowHandle(), QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier, esc,
                      false, 1);
    qt_handleKeyEvent(room.windowHandle(), QEvent::KeyRelease, Qt::Key_Escape, Qt::NoModifier, esc,
                      false, 1);
  };

  f.window.activateWindow();  // (Qt matches shortcuts only with an active window)
  Settle();
  room.show();
  Settle();
  ASSERT_TRUE(room.isVisible());
  ASSERT_EQ(QApplication::activeWindow(), &f.window);
  EXPECT_TRUE(room.testAttribute(Qt::WA_DontShowOnScreen));
  escape(false);  // without the pause the shortcut takes it, the window stays
  Settle();
  EXPECT_EQ(exits, 1);
  EXPECT_TRUE(room.isVisible());

  escape(true);
  Settle();
  EXPECT_EQ(exits, 1);
  EXPECT_FALSE(room.isVisible());
  EXPECT_TRUE(esc_shortcut->isEnabled());
}
