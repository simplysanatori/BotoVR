// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// SPDX-License-Identifier: GPL-3.0-or-later

// The VR home panel's Qt side end to end (DolphinQt/VRMirror.h): images of the window only while
// the panel shows, and the beam's events through Common::VR::HomePanel::Send as the VR side sends
// them. Runs on Qt's offscreen platform.

#include <memory>

#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QElapsedTimer>
#include <QListWidget>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QScrollBar>
#include <QThread>
#include <QVBoxLayout>

#include <gtest/gtest.h>

#include "Common/VR/HomePanel.h"
#include "Common/VR/HomePanelLayout.h"
#include "DolphinQt/VRMirror.h"
#include "QtTestApp.h"

namespace HomePanel = Common::VR::HomePanel;
namespace Layout = Common::VR::HomePanelLayout;
using Common::VR::HomePanelEvent;
using QtTestApp::Settle;
using QtTestApp::WaitFor;
using Type = HomePanelEvent::Type;
using Button = HomePanelEvent::Button;

namespace
{
Layout::Rect ToRect(const QRect& r)
{
  return {r.x(), r.y(), r.width(), r.height()};
}

struct Fixture
{
  QtTestApp::AppFirst app_first;
  QMainWindow window;
  QMenu* file = nullptr;
  int opened = 0;
  QListWidget* list = nullptr;
  int double_clicks = 0;
  std::unique_ptr<VRMirror> mirror;
  QElapsedTimer last_click;

  explicit Fixture(bool shown = true)
  {
    file = window.menuBar()->addMenu(QStringLiteral("File"));
    QObject::connect(file->addAction(QStringLiteral("Open")), &QAction::triggered,
                     [this] { opened++; });
    list = new QListWidget;
    for (int i = 0; i < 300; i++)
      list->addItem(QStringLiteral("Game %1").arg(i));
    QObject::connect(list, &QListWidget::itemDoubleClicked, [this] { double_clicks++; });
    window.setCentralWidget(list);
    window.resize(780, 540);
    window.show();
    Settle();
    HomePanel::SetShown(shown);
    mirror = std::make_unique<VRMirror>(&window, true);
  }
  ~Fixture()
  {
    mirror->SetActive(false);
    Settle();
    mirror.reset();
    HomePanel::SetShown(false);
    HomePanel::SetImage({});
  }

  std::shared_ptr<const Common::VR::HomePanelImage> Image() const { return HomePanel::GetImage(); }
  bool WaitForImage() const
  {
    return WaitFor([this] { return Image() != nullptr; });
  }

  // The panel's area: the window, and a dialog over it with its title strip.
  QRect Canvas(const QWidget* dialog = nullptr) const
  {
    Layout::Rect r = ToRect(window.geometry());
    if (dialog)
      r = Layout::Unite(r, Layout::WithTitle(ToRect(dialog->geometry())));
    return QRect(r.x, r.y, r.width, r.height);
  }

  void Send(Type type, QPoint global, Button button = Button::Left, float wheel = 0.0f,
            const QWidget* dialog = nullptr)
  {
    const QRect canvas = Canvas(dialog);
    HomePanelEvent e;
    e.type = type;
    e.button = button;
    e.u = static_cast<float>((global.x() + 0.5 - canvas.x()) / canvas.width());
    e.v = static_cast<float>((global.y() + 0.5 - canvas.y()) / canvas.height());
    e.wheel = wheel;
    HomePanel::Send(e);
    Settle();
  }
  // A click of its own: never the second half of a double click with the click before (as a
  // player's clicks a moment apart).
  void Click(QPoint global, Button button = Button::Left, const QWidget* dialog = nullptr)
  {
    const qint64 wait = QApplication::doubleClickInterval() + 50 - last_click.elapsed();
    if (last_click.isValid() && wait > 0)
      QThread::msleep(static_cast<unsigned long>(wait));
    last_click.start();
    Send(Type::Move, global, button, 0.0f, dialog);
    Send(Type::Press, global, button, 0.0f, dialog);
    Send(Type::Release, global, button, 0.0f, dialog);
  }
  void Escape()
  {
    HomePanelEvent e;
    e.type = Type::Escape;
    HomePanel::Send(e);
    Settle();
  }

  QPoint MenuBarFile() const
  {
    const QRect r = window.menuBar()->actionGeometry(file->menuAction());
    return window.menuBar()->mapToGlobal(r.center());
  }
  QPoint ListItem(int row) const
  {
    return list->viewport()->mapToGlobal(list->visualItemRect(list->item(row)).center());
  }
};

// Where a child of a window kept off the screen is: its window's widget geometry (its QWindow is
// never moved).
QPoint GlobalIn(const QWidget* window, const QWidget* child)
{
  return window->geometry().topLeft() + child->mapTo(window, child->rect().center());
}
}  // namespace

TEST(VRMirror, ImagesOnlyWhileThePanelShows)
{
  Fixture f(false);
  EXPECT_FALSE(HomePanel::HasHandler());
  f.mirror->SetActive(true);
  EXPECT_TRUE(HomePanel::HasHandler());
  EXPECT_EQ(f.window.windowOpacity(), 0.0);  // see-through, still shown
  EXPECT_TRUE(f.window.isVisible());
  QtTestApp::Run(250);
  EXPECT_EQ(f.Image(), nullptr);

  HomePanel::SetShown(true);
  ASSERT_TRUE(f.WaitForImage());
  const auto image = f.Image();
  const Layout::Size canvas{f.window.width(), f.window.height()};
  const double window_scale = VRMirror::WindowScaleFrom(qEnvironmentVariable("QT_SCALE_FACTOR"));
  const float panel_scale = Layout::PanelScale(canvas, canvas, window_scale);
  const Layout::Size px = Layout::ImageSize(canvas, Layout::PixelScale(canvas, panel_scale));
  EXPECT_EQ(image->width, static_cast<uint32_t>(px.width));
  EXPECT_EQ(image->height, static_cast<uint32_t>(px.height));
  EXPECT_EQ(image->rgba.size(), static_cast<size_t>(px.width) * px.height * 4);
  EXPECT_FLOAT_EQ(image->panel_scale, panel_scale);
  EXPECT_LE(image->width, static_cast<uint32_t>(Layout::MAX_PIXELS));
  // Opaque.
  EXPECT_EQ(image->rgba[3], 255);

  // No capture while a game runs: the window changes, the image does not until the game stops.
  f.mirror->SetGameRunning(true);
  EXPECT_FALSE(f.mirror->Capturing());
  f.list->scrollToBottom();
  QtTestApp::Run(250);
  EXPECT_EQ(f.Image(), image);
  f.mirror->SetGameRunning(false);
  EXPECT_TRUE(WaitFor([&] { return f.Image() != image; }));

  // Back out of VR: no input, no image, opaque.
  f.mirror->SetActive(false);
  EXPECT_FALSE(HomePanel::HasHandler());
  EXPECT_EQ(f.Image(), nullptr);
  EXPECT_EQ(f.window.windowOpacity(), 1.0);
  // And in again: an image at once, though the window has not changed.
  f.mirror->SetActive(true);
  EXPECT_TRUE(f.WaitForImage());
}

TEST(VRMirror, BeamOpensTheMenuBarAndRunsAnItem)
{
  Fixture f;
  f.mirror->SetActive(true);
  f.Click(f.MenuBarFile());
  ASSERT_TRUE(f.file->isVisible());
  EXPECT_TRUE(f.file->testAttribute(Qt::WA_DontShowOnScreen));
  EXPECT_EQ(QApplication::activePopupWidget(), f.file);

  const QRect item = f.file->actionGeometry(f.file->actions().at(0));
  const QPoint on_item = f.file->geometry().topLeft() + item.center();
  f.Send(Type::Move, on_item + QPoint(-10, 0));
  f.Click(on_item);
  EXPECT_EQ(f.opened, 1);
  EXPECT_FALSE(f.file->isVisible());

  // B closes an open menu.
  f.Click(f.MenuBarFile());
  ASSERT_TRUE(f.file->isVisible());
  f.Escape();
  EXPECT_FALSE(f.file->isVisible());
  EXPECT_EQ(QApplication::activePopupWidget(), nullptr);
}

TEST(VRMirror, DoubleClickAndWheel)
{
  Fixture f;
  f.mirror->SetActive(true);
  const QPoint item = f.ListItem(1);
  f.Send(Type::Move, item);
  f.Send(Type::Press, item);
  f.Send(Type::Release, item);
  f.Send(Type::Press, item);
  f.Send(Type::Release, item);
  EXPECT_EQ(f.double_clicks, 1);

  ASSERT_EQ(f.list->verticalScrollBar()->value(), 0);
  f.Send(Type::Wheel, item, Button::Left, -3.0f);  // three notches down
  EXPECT_GT(f.list->verticalScrollBar()->value(), 0);
  const int down = f.list->verticalScrollBar()->value();
  f.Send(Type::Wheel, item, Button::Left, 1.0f);
  EXPECT_LT(f.list->verticalScrollBar()->value(), down);
}

TEST(VRMirror, RightClickOpensTheContextMenu)
{
  Fixture f;
  f.mirror->SetActive(true);
  QMenu context;
  int favorites = 0;
  QObject::connect(context.addAction(QStringLiteral("Favorite")), &QAction::triggered,
                   [&] { favorites++; });
  context.addAction(QStringLiteral("Properties"));
  int menus = 0;
  f.list->setContextMenuPolicy(Qt::CustomContextMenu);
  QObject::connect(f.list, &QWidget::customContextMenuRequested, [&](const QPoint& at) {
    menus++;
    context.popup(f.list->viewport()->mapToGlobal(at));
  });

  const QPoint item = f.ListItem(2);
  f.Click(item, Button::Right);
  ASSERT_EQ(menus, 1);
  ASSERT_EQ(QApplication::activePopupWidget(), &context);
  const QPoint on_favorite =
      context.geometry().topLeft() + context.actionGeometry(context.actions().at(0)).center();
  f.Send(Type::Move, on_favorite + QPoint(-10, 0));
  f.Click(on_favorite);
  EXPECT_EQ(favorites, 1);
  EXPECT_FALSE(context.isVisible());

  // Again after B closed it.
  f.Click(item, Button::Right);
  EXPECT_EQ(menus, 2);
  f.Escape();
  EXPECT_FALSE(context.isVisible());
  f.Click(item, Button::Right);
  EXPECT_EQ(menus, 3);
  EXPECT_EQ(QApplication::activePopupWidget(), &context);
  f.Escape();
}

TEST(VRMirror, DialogsAreOnThePanel)
{
  Fixture f;
  f.mirror->SetActive(true);
  ASSERT_TRUE(f.WaitForImage());

  QDialog dialog(&f.window);
  dialog.setWindowTitle(QStringLiteral("Properties"));
  auto* layout = new QVBoxLayout(&dialog);
  auto* ok = new QPushButton(QStringLiteral("OK"));
  layout->addWidget(ok);
  QObject::connect(ok, &QPushButton::clicked, &dialog, &QDialog::accept);
  dialog.resize(300, 200);
  dialog.show();
  Settle();
  EXPECT_TRUE(dialog.testAttribute(Qt::WA_DontShowOnScreen));
  // Centred over the window.
  const Layout::Rect fitted = Layout::FitDialog(ToRect(f.window.geometry()), {300, 200}, {0, 0});
  EXPECT_EQ(dialog.geometry(), QRect(fitted.x, fitted.y, fitted.width, fitted.height));

  // The beam clicks its button.
  f.Click(GlobalIn(&dialog, ok), Button::Left, &dialog);
  EXPECT_FALSE(dialog.isVisible());
  EXPECT_EQ(dialog.result(), QDialog::Accepted);

  // The close button on the title strip the panel draws.
  dialog.show();
  Settle();
  ASSERT_TRUE(dialog.isVisible());
  const Layout::Rect close = Layout::CloseBox(Layout::TitleStrip(ToRect(dialog.geometry())));
  f.Click(QPoint(close.x + close.width / 2, close.y + close.height / 2), Button::Left, &dialog);
  EXPECT_FALSE(dialog.isVisible());

  // B closes a dialog.
  dialog.show();
  Settle();
  f.Escape();
  EXPECT_FALSE(dialog.isVisible());

  // One larger than the window grows the panel.
  dialog.setMinimumSize(f.window.width() + 200, f.window.height());
  dialog.show();
  Settle();
  EXPECT_TRUE(WaitFor([&] {
    const auto image = f.Image();
    return image && image->panel_scale > 1.01f;
  }));
  dialog.hide();
}

// A combo box in a dialog kept off the screen: its list opens where the combo box is on the panel,
// and the beam picks an item.
TEST(VRMirror, ComboBoxInADialog)
{
  Fixture f;
  f.mirror->SetActive(true);
  ASSERT_TRUE(f.WaitForImage());

  QDialog dialog(&f.window);
  auto* layout = new QVBoxLayout(&dialog);
  auto* combo = new QComboBox;
  combo->addItems({QStringLiteral("Off"), QStringLiteral("Low"), QStringLiteral("High")});
  layout->addWidget(combo);
  dialog.resize(300, 200);
  dialog.show();
  Settle();
  ASSERT_TRUE(dialog.testAttribute(Qt::WA_DontShowOnScreen));
  const QPoint at = GlobalIn(&dialog, combo);
  f.Click(at, Button::Left, &dialog);
  QWidget* popup = QApplication::activePopupWidget();
  ASSERT_NE(popup, nullptr);
  // Next to the combo box, not somewhere else on the screen.
  const QRect combo_rect(dialog.geometry().topLeft() + combo->mapTo(&dialog, QPoint()),
                         combo->size());
  EXPECT_TRUE(popup->geometry().intersects(combo_rect.adjusted(-4, -200, 4, 200)));
  auto* view = combo->view();
  const QRect high = view->visualRect(combo->model()->index(2, 0));
  const QPoint on_high =
      popup->geometry().topLeft() + view->viewport()->mapTo(popup, high.center());
  f.Send(Type::Move, on_high + QPoint(0, -2), Button::Left, 0.0f, &dialog);
  f.Click(on_high, Button::Left, &dialog);
  EXPECT_EQ(combo->currentIndex(), 2);
  EXPECT_EQ(QApplication::activePopupWidget(), nullptr);
  dialog.hide();
}

TEST(VRMirror, OpenDialogClosedWhenVrEnds)
{
  Fixture f;
  f.mirror->SetActive(true);
  QPointer<QMessageBox> box = new QMessageBox(QMessageBox::Question, QStringLiteral("Stop"),
                                              QStringLiteral("Stop the game?"),
                                              QMessageBox::Yes | QMessageBox::No, &f.window);
  box->setAttribute(Qt::WA_DeleteOnClose);
  box->setWindowModality(Qt::ApplicationModal);
  box->show();
  Settle();
  ASSERT_TRUE(box->isVisible());
  EXPECT_TRUE(box->testAttribute(Qt::WA_DontShowOnScreen));
  f.mirror->SetActive(false);
  Settle();
  EXPECT_TRUE(!box || !box->isVisible());
  EXPECT_EQ(QApplication::activeModalWidget(), nullptr);

  // The window takes the mouse again (a real click, not the beam's).
  QWindow* win = f.window.windowHandle();
  const QPoint at = f.window.menuBar()->mapTo(
      &f.window, f.window.menuBar()->actionGeometry(f.file->menuAction()).center());
  qt_handleMouseEvent(win, at, f.window.mapToGlobal(QPointF(at)), Qt::LeftButton, Qt::LeftButton,
                      QEvent::MouseButtonPress, Qt::NoModifier, 900000);
  qt_handleMouseEvent(win, at, f.window.mapToGlobal(QPointF(at)), Qt::NoButton, Qt::LeftButton,
                      QEvent::MouseButtonRelease, Qt::NoModifier, 900010);
  Settle();
  EXPECT_TRUE(f.file->isVisible());
  f.file->hide();
}

TEST(VRMirror, WindowScaleFromQtScaleFactor)
{
  EXPECT_DOUBLE_EQ(VRMirror::WindowScaleFrom(QString()), 1.0);
  EXPECT_DOUBLE_EQ(VRMirror::WindowScaleFrom(QStringLiteral("1.5")), 1.5);
  EXPECT_DOUBLE_EQ(VRMirror::WindowScaleFrom(QStringLiteral(" 2 ")), 2.0);
  EXPECT_DOUBLE_EQ(VRMirror::WindowScaleFrom(QStringLiteral("0.75")), 1.0);
  EXPECT_DOUBLE_EQ(VRMirror::WindowScaleFrom(QStringLiteral("abc")), 1.0);
}
