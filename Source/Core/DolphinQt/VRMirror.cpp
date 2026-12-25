// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// SPDX-License-Identifier: GPL-3.0-or-later

#include "DolphinQt/VRMirror.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <optional>
#include <utility>

#include <QApplication>
#include <QColor>
#include <QCoreApplication>
#include <QDialog>
#include <QEvent>
#include <QFont>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QImage>
#include <QMainWindow>
#include <QPainter>
#include <QPalette>
#include <QPen>
#include <QStyleHints>
#include <QWidget>
#include <QWindow>

#include "Common/Logging/Log.h"
#include "Common/VR/HomePanelLayout.h"
#include "DolphinQt/VROffscreen.h"

QT_BEGIN_NAMESPACE
// QtGui's entry points for synthetic input (exported for QtTest, which declares them the same way
// in qtestmouse.h, qtestwheel.h and qtestkeyboard.h). They go through QWindowSystemInterface, so
// Qt handles them as real input: enter and leave, popups taking the mouse, double-click detection,
// context menus, modal blocking.
Q_GUI_EXPORT void qt_handleMouseEvent(QWindow* window, const QPointF& local, const QPointF& global,
                                      Qt::MouseButtons state, Qt::MouseButton button,
                                      QEvent::Type type, Qt::KeyboardModifiers mods, int timestamp);
Q_GUI_EXPORT void qt_handleWheelEvent(QWindow* window, const QPointF& local, const QPointF& global,
                                      QPoint pixelDelta, QPoint angleDelta,
                                      Qt::KeyboardModifiers mods, Qt::ScrollPhase phase);
Q_GUI_EXPORT void qt_handleKeyEvent(QWindow* w, QEvent::Type t, int k, Qt::KeyboardModifiers mods,
                                    const QString& text, bool autorep, ushort count);
QT_END_NAMESPACE

namespace Layout = Common::VR::HomePanelLayout;
using Common::VR::HomePanelEvent;
using Common::VR::HomePanelImage;

// The VR thread's handle on the mirror: outlives it, so a late event is dropped.
struct VRMirrorInbox
{
  std::mutex mutex;
  VRMirror* owner = nullptr;
};

namespace
{
constexpr int SHOWN_POLL_MS = 100;

bool IsDialogLike(const QWidget* w)
{
  const Qt::WindowType type = w->windowType();
  return type == Qt::Dialog || type == Qt::Window || type == Qt::Tool || type == Qt::Sheet;
}

bool IsRenderWindow(const QWidget* w)
{
  return w->inherits("RenderWidget");
}

Layout::Rect ToRect(const QRect& r)
{
  return {r.x(), r.y(), r.width(), r.height()};
}

QRect ToQRect(const Layout::Rect& r)
{
  return QRect(r.x, r.y, r.width, r.height);
}

Layout::Size ToSize(const QSize& s)
{
  return {s.width(), s.height()};
}

const char* ClassName(const QWidget* w)
{
  return w->metaObject()->className();
}
}  // namespace

double VRMirror::WindowScaleFrom(const QString& qt_scale_factor)
{
  bool ok = false;
  const double value = qt_scale_factor.trimmed().toDouble(&ok);
  return Layout::WindowScale(ok ? value : 1.0);
}

VRMirror::VRMirror(QMainWindow* main, bool see_through)
    : QObject(main), m_main(main), m_see_through(see_through),
      m_window_scale(WindowScaleFrom(qEnvironmentVariable("QT_SCALE_FACTOR")))
{
  m_since_capture.start();
  m_capture_timer.setSingleShot(true);
  connect(&m_capture_timer, &QTimer::timeout, this, [this] { Capture(); });
  m_refresh_timer.setInterval(1000);
  connect(&m_refresh_timer, &QTimer::timeout, this, [this] { Capture(); });
  m_shown_timer.setInterval(SHOWN_POLL_MS);
  connect(&m_shown_timer, &QTimer::timeout, this, [this] { PollShown(); });
  m_qt_drag_distance = QGuiApplication::styleHints()->startDragDistance();

  m_inbox = std::make_shared<VRMirrorInbox>();
  m_inbox->owner = this;
  // Also while not active: a window kept off the screen that hid later still leaves Qt's modal
  // list, and a popup kept off the screen still opens for Qt (VROffscreen.h).
  qApp->installEventFilter(this);
}

VRMirror::~VRMirror()
{
  {
    std::scoped_lock lock{m_inbox->mutex};
    m_inbox->owner = nullptr;
  }
  if (m_active)
    Common::VR::HomePanel::SetHandler({});
  qApp->removeEventFilter(this);
}

void VRMirror::SetActive(bool vr_home)
{
  if (m_active == vr_home)
    return;
  m_active = vr_home;
#ifdef _WIN32
  // Windows' own file and colour pickers are windows the panel cannot draw; in VR, Qt's own.
  QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs, vr_home);
#endif
  if (vr_home)
  {
    // Windows that exist already (menus and dialogs shown again and again) were polished before;
    // take the hidden ones off the screen now.
    for (QWidget* w : QApplication::topLevelWidgets())
      VROffscreen::Keep(w, m_main);
    m_last_image.reset();  // (SetHandler({}) dropped the panel's image: the next one is sent)
    m_logged_size = {};
    Common::VR::HomePanel::SetHandler([inbox = m_inbox](const HomePanelEvent& e) {
      std::scoped_lock lock{inbox->mutex};
      if (inbox->owner)
        inbox->owner->Queue(e);
    });
    m_shown = Common::VR::HomePanel::IsShown();
    m_shown_timer.start();
    SetSeeThrough(true);
    INFO_LOG_FMT(COMMON, "VR home panel: Boto VR's window (Window Scale {}%)",
                 std::lround(m_window_scale * 100.0));
  }
  else
  {
    Common::VR::HomePanel::SetHandler({});
    m_shown_timer.stop();
    m_shown = false;
    {
      std::scoped_lock lock{m_queue_mutex};
      m_queue.clear();
    }
    VROffscreen::PointerIn(m_pointer_in, nullptr, {}, {});
    m_buttons = Qt::NoButton;
    m_grab = nullptr;
    m_strip_held = false;
    m_strip_press = nullptr;
    m_last_global = QPointF(-1.0, -1.0);
    VROffscreen::Release(m_main, this);  // closed before it may map
    SetSeeThrough(false);
    if (m_main)
    {
      m_main->raise();
      m_main->activateWindow();
    }
  }
  ApplyDragDistance();
  Shown();
}

void VRMirror::SetGameRunning(bool running)
{
  if (m_game_running == running)
    return;
  m_game_running = running;
  Shown();
}

void VRMirror::SetSeeThrough(bool see_through)
{
  if (!m_main || !m_see_through || m_faded == see_through)
    return;
  if (see_through && QGuiApplication::platformName() != QStringLiteral("xcb"))
  {
    WARN_LOG_FMT(COMMON, "VR home panel: a see-through window needs X11 (Qt platform {})",
                 QGuiApplication::platformName().toStdString());
  }
  // On xcb this is _NET_WM_WINDOW_OPACITY; gamescope skips windows at 0 (the window stays mapped
  // and keeps the keyboard focus gamescope expects).
  m_main->setWindowOpacity(see_through ? 0.0 : 1.0);
  m_faded = see_through;
  INFO_LOG_FMT(COMMON, "VR home panel: window {}",
               see_through ? "see-through (still mapped)" : "opaque again");
}

void VRMirror::PollShown()
{
  const bool shown = Common::VR::HomePanel::IsShown();
  if (shown == m_shown)
    return;
  m_shown = shown;
  Shown();
}

void VRMirror::Shown()
{
  // No menu outlives the panel it was opened on (a game starting or stopping, the panel hidden or
  // shown, VR ending): it is closed when the panel hides or shows.
  if (Capturing() != m_panel_live)
  {
    m_panel_live = Capturing();
    if (const int closed = VROffscreen::CloseAllPopups())
    {
      INFO_LOG_FMT(COMMON, "VR home panel {}: {} popup(s) closed",
                   m_panel_live ? "shown" : "hidden", closed);
    }
    if (!m_panel_live)
    {
      INFO_LOG_FMT(COMMON, "VR home panel hidden ({} captures, {} images sent, {} ms per capture)",
                   m_captures, m_published, m_captures ? m_total_cost_ms / m_captures : 0);
    }
  }
  if (!Capturing())
  {
    m_capture_timer.stop();
    m_refresh_timer.stop();
  }
  else
  {
    m_refresh_timer.start();
    MarkDirty();
  }
}

int VRMirror::Timestamp() const
{
  // One clock for the whole run (Qt's double-click check compares with the last press it saw),
  // and never the same time twice, as QTest's: with events in the same millisecond, a quick double
  // click came through as two single clicks.
  static const QElapsedTimer clock = [] {
    QElapsedTimer t;
    t.start();
    return t;
  }();
  static int last = 0;
  last = std::max(last + 1, static_cast<int>(clock.elapsed()));
  return last;
}

QRect VRMirror::Near() const
{
  return m_main ? ToQRect(Layout::Near(ToRect(m_main->geometry()))) : QRect{};
}

QRect VRMirror::Canvas() const
{
  if (!m_main)
    return {};
  // The main window, grown to hold a dialog that does not fit on it (with its title strip).
  Layout::Rect r = ToRect(m_main->geometry());
  const QRect area = Near();
  for (QWidget* w : QApplication::topLevelWidgets())
  {
    if (w != m_main && w->isVisible() && IsDialogLike(w) && !IsRenderWindow(w) &&
        w->geometry().intersects(area))
    {
      r = Layout::Unite(r, Layout::WithTitle(ToRect(w->geometry())));
    }
  }
  return ToQRect(r);
}

std::vector<QWidget*> VRMirror::Stack() const
{
  std::vector<QWidget*> windows, popups, tips;
  QWidget* const modal = QApplication::activeModalWidget();
  QWidget* const popup = QApplication::activePopupWidget();
  const QRect area = Near();
  for (QWidget* w : QApplication::topLevelWidgets())
  {
    if (w == m_main || !w->isVisible() || IsRenderWindow(w) || !w->geometry().intersects(area))
    {
      continue;
    }
    switch (w->windowType())
    {
    case Qt::ToolTip:
      tips.push_back(w);
      break;
    case Qt::Popup:
      popups.push_back(w);
      break;
    default:
      windows.push_back(w);
      break;
    }
  }
  // In the order they were shown or raised, then the modal dialog and the newest popup on top.
  const auto rank = [this](QWidget* w) {
    for (std::size_t i = 0; i < m_raised.size(); i++)
    {
      if (m_raised[i] == w)
        return static_cast<int>(i);
    }
    return -1;
  };
  std::stable_sort(windows.begin(), windows.end(),
                   [&](QWidget* a, QWidget* b) { return rank(a) < rank(b); });
  std::stable_partition(windows.begin(), windows.end(), [&](QWidget* w) { return w != modal; });
  std::stable_partition(popups.begin(), popups.end(), [&](QWidget* w) { return w != popup; });
  windows.insert(windows.end(), popups.begin(), popups.end());
  windows.insert(windows.end(), tips.begin(), tips.end());
  return windows;
}

QWidget* VRMirror::WindowAt(const QPoint& global) const
{
  // An open popup has the mouse (as with a pointer grab); Qt closes it on a click outside.
  if (QWidget* popup = QApplication::activePopupWidget())
    return popup;
  const auto stack = Stack();
  for (auto it = stack.rbegin(); it != stack.rend(); ++it)
  {
    if ((*it)->windowType() != Qt::ToolTip && (*it)->geometry().contains(global))
      return *it;
  }
  return m_main;
}

QRect VRMirror::TitleStrip(const QWidget* w) const
{
  if (!w || w == m_main || !w->isWindow() || !IsDialogLike(w) || IsRenderWindow(w))
    return {};
  return ToQRect(Layout::TitleStrip(ToRect(w->geometry())));
}

QRect VRMirror::CloseBox(const QWidget* w) const
{
  const QRect strip = TitleStrip(w);
  if (strip.isEmpty())
    return {};
  // The window's own flags: a window that asked for no close button gets none here either.
  const Qt::WindowFlags flags = w->windowFlags();
  if ((flags & Qt::CustomizeWindowHint) && !(flags & Qt::WindowCloseButtonHint))
    return {};
  return ToQRect(Layout::CloseBox(ToRect(strip)));
}

QWidget* VRMirror::StripAt(const QPoint& global) const
{
  const auto stack = Stack();
  for (auto it = stack.rbegin(); it != stack.rend(); ++it)
  {
    QWidget* w = *it;
    if (w->windowType() == Qt::ToolTip)
      continue;
    if (w->geometry().contains(global))
      return nullptr;  // a window above is there
    if (TitleStrip(w).contains(global))
      return w;
  }
  return nullptr;
}

bool VRMirror::TitleStripClick(const HomePanelEvent& e, const QPointF& global)
{
  using Type = HomePanelEvent::Type;
  const QPoint at = global.toPoint();
  if (e.type == Type::Press)
  {
    QWidget* w = StripAt(at);
    if (!w)
      return false;
    m_strip_held = true;
    m_strip_press = nullptr;
    // A modal dialog over the window: its close button does nothing, as on the desktop.
    QWidget* modal = QApplication::activeModalWidget();
    if (CloseBox(w).contains(at) && (!modal || modal == w))
      m_strip_press = w;
    INFO_LOG_FMT(COMMON, "VR home panel: press on the title strip of {}{}", ClassName(w),
                 m_strip_press ? " (close button)" : "");
    return true;
  }
  if (e.type == Type::Release && m_strip_held)
  {
    m_strip_held = false;
    const QPointer<QWidget> w = m_strip_press;
    m_strip_press = nullptr;
    if (w && w->isVisible() && CloseBox(w).contains(at))
    {
      INFO_LOG_FMT(COMMON, "VR home panel: close button closes {}", ClassName(w));
      w->close();
    }
    return true;
  }
  return false;
}

void VRMirror::CloseAfterEscape(QWidget* target)
{
  if (!target || target == m_main || !target->isWindow() || target->windowType() == Qt::Popup ||
      qobject_cast<QDialog*>(target))
  {
    return;
  }
  QPointer<QWidget> window{target};
  QTimer::singleShot(0, this, [this, window] {
    if (window && window != m_main && window->isVisible())
    {
      INFO_LOG_FMT(COMMON, "VR home panel: B closes {} (Escape left it open)", ClassName(window));
      window->close();
      MarkDirty();
    }
  });
}

void VRMirror::RefocusMain()
{
  QPointer<QMainWindow> window = m_main;
  QTimer::singleShot(0, this, [window] {
    // Not while a popup or modal dialog still has the keyboard (activating the main window would
    // close the popup under it).
    if (window && !QApplication::activePopupWidget() && !QApplication::activeModalWidget())
    {
      window->raise();
      window->activateWindow();
    }
  });
}

void VRMirror::ApplyDragDistance()
{
  if (m_qt_drag_distance < 0)
    return;
  int distance = m_qt_drag_distance;
  if (m_active && m_main)
  {
    distance =
        std::max(distance, static_cast<int>(std::lround(m_main->width() * Layout::DRAG_FRACTION)));
  }
  if (QGuiApplication::styleHints()->startDragDistance() != distance)
  {
    QGuiApplication::styleHints()->setStartDragDistance(distance);
    INFO_LOG_FMT(COMMON, "VR home panel: start-drag distance {} pixels", distance);
  }
}

bool VRMirror::FilterVr(QObject* object, QEvent* event)
{
  switch (event->type())
  {
  case QEvent::ToolTip:
    return true;  // no tooltips in VR (they are windows, and the beam's hover is not a mouse's)
  case QEvent::Polish:
  case QEvent::ShowToParent:
  case QEvent::WinIdChange:
    if (auto* w = qobject_cast<QWidget*>(object))
      VROffscreen::Keep(w, m_main);
    return false;
  case QEvent::Show:
  case QEvent::Hide:
  {
    auto* w = qobject_cast<QWidget*>(object);
    if (!w || w == m_main || !w->isWindow())
      return false;
    const bool shown = event->type() == QEvent::Show;
    INFO_LOG_FMT(COMMON, "VR home panel: top-level {} {} ({}, window type {})", ClassName(w),
                 shown ? "shown" : "hidden",
                 w->testAttribute(Qt::WA_DontShowOnScreen) ? "off the screen" : "ON THE SCREEN",
                 static_cast<int>(w->windowType()));
    if (!shown)
      RefocusMain();
    return false;
  }
  default:
    return false;
  }
}

bool VRMirror::eventFilter(QObject* object, QEvent* event)
{
  const QEvent::Type type = event->type();
  // A window kept off the screen that hid without the attribute (a message box) leaves Qt's modal
  // list here, in VR and after (VROffscreen.h).
  if (type == QEvent::Hide)
  {
    if (auto* w = qobject_cast<QWidget*>(object); w && w != m_main && w->isWindow())
      VROffscreen::DropStaleModal(w);
  }
  // The windows' order on the panel, as a window manager keeps it: one that shows or is raised goes
  // on top (Qt's list of top-level windows is in creation order).
  if (type == QEvent::Show || type == QEvent::ZOrderChange)
  {
    if (auto* w = qobject_cast<QWidget*>(object); w && w != m_main && w->isWindow() &&
                                                  w->windowType() != Qt::Popup &&
                                                  w->windowType() != Qt::ToolTip)
    {
      std::erase_if(m_raised, [w](const QPointer<QWidget>& p) { return !p || p == w; });
      m_raised.emplace_back(w);
    }
  }
  // In VR a popup stays on the panel (Qt keeps it on the screen, which can be larger than the
  // window: a context menu low in the game list reached past the panel's edge).
  if (type == QEvent::Show && m_active)
  {
    if (auto* w = qobject_cast<QWidget*>(object); w && w->windowType() == Qt::Popup)
      FitPopup(w);
  }
  // A menu or list kept off the screen is an open popup for Qt too, so it takes the beam, closes on
  // a click outside or Escape, and leaves the panel when it hides.
  if (type == QEvent::ShowToParent)
  {
    if (auto* w = qobject_cast<QWidget*>(object); w && w->isWindow())
      VROffscreen::OpenPopup(w);
  }
  if (m_active && FilterVr(object, event))
    return true;
  if (!Capturing() || m_capturing)
    return false;
  switch (type)
  {
  case QEvent::UpdateRequest:
  case QEvent::Paint:
  case QEvent::Hide:
  case QEvent::Move:
  case QEvent::Resize:
  case QEvent::WindowStateChange:
    MarkDirty();
    break;
  case QEvent::Show:
    MarkDirty();
    if (auto* w = qobject_cast<QWidget*>(object);
        w && w != m_main && w->isWindow() && IsDialogLike(w) && !IsRenderWindow(w))
    {
      QPointer<QWidget> dialog{w};
      QTimer::singleShot(0, this, [this, dialog] {
        if (dialog)
          FitDialog(dialog);
      });
    }
    break;
  default:
    break;
  }
  return false;
}

void VRMirror::FitPopup(QWidget* popup)
{
  if (!m_main)
    return;
  const QRect area = Canvas();
  const QRect before = popup->geometry();
  const QRect after = ToQRect(Layout::FitPopup(ToRect(before), ToRect(area)));
  if (after != before)
  {
    INFO_LOG_FMT(COMMON, "VR home panel: {} moved onto the panel ({},{} to {},{})",
                 ClassName(popup), before.x() - area.x(), before.y() - area.y(),
                 after.x() - area.x(), after.y() - area.y());
    popup->move(after.topLeft() + (popup->pos() - popup->geometry().topLeft()));
  }
}

void VRMirror::FitDialog(QWidget* dialog)
{
  if (!m_main || !dialog->isVisible())
    return;
  const QRect target = ToQRect(Layout::FitDialog(ToRect(m_main->geometry()), ToSize(dialog->size()),
                                                 ToSize(dialog->minimumSize())));
  if (target.size() != dialog->size())
    dialog->resize(target.size());
  if (dialog->geometry().topLeft() != target.topLeft())
    dialog->move(target.topLeft() + (dialog->pos() - dialog->geometry().topLeft()));  // frame
  MarkDirty();
}

void VRMirror::MarkDirty()
{
  if (!Capturing() || m_capturing)
    return;
  if (!m_capture_timer.isActive())
  {
    // At most 30 a second, and the GUI thread keeps at least half of its time.
    const qint64 gap = std::max(Layout::CAPTURE_MS, 2 * m_last_cost_ms);
    m_capture_timer.start(static_cast<int>(std::max<qint64>(0, gap - m_since_capture.elapsed())));
  }
}

void VRMirror::Capture()
{
  if (!m_main || !Capturing() || m_capturing)
    return;
  m_since_capture.restart();
  QElapsedTimer cost;
  cost.start();
  const auto account = [&] {
    m_last_cost_ms = static_cast<int>(cost.elapsed());
    m_total_cost_ms += m_last_cost_ms;
  };
  const QRect canvas = Canvas();
  if (canvas.isEmpty())
    return;
  const float panel_scale =
      Layout::PanelScale(ToSize(canvas.size()), ToSize(m_main->size()), m_window_scale);
  const double s = Layout::PixelScale(ToSize(canvas.size()), panel_scale);
  const Layout::Size px = Layout::ImageSize(ToSize(canvas.size()), s);
  if (px.width <= 0 || px.height <= 0)
    return;
  QImage img(px.width, px.height, QImage::Format_ARGB32_Premultiplied);
  img.setDevicePixelRatio(s);
  img.fill(m_main->palette().color(QPalette::Window));
  m_capturing = true;
  {
    QPainter p(&img);
    m_main->render(&p, m_main->geometry().topLeft() - canvas.topLeft(), QRegion(),
                   QWidget::DrawWindowBackground | QWidget::DrawChildren);
    bool dimmed = false;
    QWidget* const modal = QApplication::activeModalWidget();
    for (QWidget* w : Stack())
    {
      const QRect r = w->geometry().translated(-canvas.topLeft());
      const bool dialog = w->windowType() != Qt::Popup && w->windowType() != Qt::ToolTip;
      if (dialog)
      {
        // The main window behind a modal dialog is dimmed, as it cannot be used.
        if (!dimmed && (w == modal || w->isModal()))
        {
          p.fillRect(QRect(QPoint(), canvas.size()), QColor(0, 0, 0, 110));
          dimmed = true;
        }
        const QRect title = ToQRect(Layout::TitleStrip(ToRect(r)));
        p.fillRect(title, w->palette().color(QPalette::Highlight).darker(130));
        // The close button (there is no window manager's).
        const QRect close = CloseBox(w).translated(-canvas.topLeft());
        if (!close.isEmpty())
        {
          p.fillRect(close.adjusted(4, 4, -4, -4), QColor(255, 255, 255, 46));
          const QPoint c = close.center();
          const int k = Layout::TITLE_HEIGHT / 5;
          p.setPen(QPen(Qt::white, 2.0, Qt::SolidLine, Qt::RoundCap));
          p.setRenderHint(QPainter::Antialiasing, true);
          p.drawLine(c + QPoint(-k, -k), c + QPoint(k, k));
          p.drawLine(c + QPoint(-k, k), c + QPoint(k, -k));
          p.setRenderHint(QPainter::Antialiasing, false);
        }
        QFont font = w->font();
        font.setBold(true);
        p.setFont(font);
        p.setPen(Qt::white);
        const int close_room = close.isEmpty() ? 0 : Layout::CLOSE_WIDTH;
        p.drawText(title.adjusted(10, 0, close.isEmpty() ? -10 : -Layout::CLOSE_WIDTH - 4, 0),
                   Qt::AlignVCenter | Qt::AlignLeft,
                   p.fontMetrics().elidedText(w->windowTitle(), Qt::ElideRight,
                                              title.width() - 14 - close_room));
      }
      w->render(&p, r.topLeft(), QRegion(), QWidget::DrawWindowBackground | QWidget::DrawChildren);
      if (dialog)
      {
        p.setPen(QColor(0, 0, 0, 170));
        p.setBrush(Qt::NoBrush);
        p.drawRect(r.adjusted(-1, -Layout::TITLE_HEIGHT, 0, 0));
      }
    }
  }
  m_capturing = false;
  m_captures++;

  const QImage rgba = img.convertToFormat(QImage::Format_RGBA8888);
  const std::size_t bytes = static_cast<std::size_t>(px.width) * px.height * 4;
  if (rgba.bytesPerLine() != px.width * 4)
  {
    account();
    return;  // cannot happen for 4-byte pixels
  }
  const uchar* bits = rgba.constBits();
  if (m_last_image && m_last_image->width == static_cast<uint32_t>(px.width) &&
      m_last_image->height == static_cast<uint32_t>(px.height) &&
      m_last_image->panel_scale == panel_scale &&
      std::memcmp(m_last_image->rgba.data(), bits, bytes) == 0)
  {
    account();
    return;  // unchanged
  }
  auto out = std::make_shared<HomePanelImage>();
  out->width = static_cast<uint32_t>(px.width);
  out->height = static_cast<uint32_t>(px.height);
  out->rgba.assign(bits, bits + bytes);
  out->panel_scale = panel_scale;
  m_last_image = out;
  m_published++;
  Common::VR::HomePanel::SetImage(std::move(out));
  account();
  if (m_logged_size != canvas.size())
  {
    m_logged_size = canvas.size();
    INFO_LOG_FMT(COMMON,
                 "VR home panel: window {}x{} at {:.2f} pixels per pixel -> {}x{}, panel {:.2f} "
                 "times its width",
                 canvas.width(), canvas.height(), s, px.width, px.height, panel_scale);
  }
}

void VRMirror::Queue(const HomePanelEvent& e)
{
  std::scoped_lock lock{m_queue_mutex};
  if (e.type == HomePanelEvent::Type::Move && !m_queue.empty() &&
      m_queue.back().type == HomePanelEvent::Type::Move)
  {
    m_queue.back() = e;  // only the newest hover position matters
  }
  else
  {
    m_queue.push_back(e);
  }
  if (!m_drain_queued)
  {
    m_drain_queued = true;
    QMetaObject::invokeMethod(this, [this] { Drain(); }, Qt::QueuedConnection);
  }
}

void VRMirror::Drain()
{
  // One event at a time: Deliver can run a nested event loop (a context menu's QMenu::exec, a
  // dialog's exec) until a later event ends it, so the events after it are handed to another
  // Drain, which that loop runs. (A right click's release, queued with its press, would otherwise
  // wait for the menu to close: the menu saw the right button held the whole time.)
  for (;;)
  {
    HomePanelEvent e;
    {
      std::scoped_lock lock{m_queue_mutex};
      if (m_queue.empty())
      {
        m_drain_queued = false;
        return;
      }
      e = m_queue.front();
      m_queue.erase(m_queue.begin());
      m_drain_queued = !m_queue.empty();
      if (m_drain_queued)
        QMetaObject::invokeMethod(this, [this] { Drain(); }, Qt::QueuedConnection);
    }
    Deliver(e);
  }
}

void VRMirror::Escape()
{
  QWidget* target = QApplication::activePopupWidget();
  if (!target)
    target = QApplication::activeModalWidget();
  if (!target)
  {
    const auto stack = Stack();
    for (auto it = stack.rbegin(); it != stack.rend() && !target; ++it)
    {
      if (IsDialogLike(*it))
        target = *it;
    }
  }
  if (!target)
    target = m_main;
  if (QWindow* win = target->windowHandle())
  {
    INFO_LOG_FMT(COMMON, "VR home panel: Escape to {}", ClassName(target));
    const QPointer<QWidget> window{target};
    const QString esc(QChar(0x1b));
    {
      // An application-wide Esc shortcut must not take it (VROffscreen.h).
      std::optional<VROffscreen::EscapeShortcutsPaused> paused;
      if (target != m_main)
        paused.emplace(m_main);
      qt_handleKeyEvent(win, QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier, esc, false, 1);
      qt_handleKeyEvent(win, QEvent::KeyRelease, Qt::Key_Escape, Qt::NoModifier, esc, false, 1);
    }
    if (window)
      CloseAfterEscape(window);
  }
  MarkDirty();
}

void VRMirror::Deliver(const HomePanelEvent& e)
{
  using Type = HomePanelEvent::Type;
  if (!m_main || !m_active)
    return;
  if (e.type == Type::Leave)
  {
    // The beam left the panel (the hover goes, as for a mouse).
    VROffscreen::PointerIn(m_pointer_in, nullptr, {}, {});
    MarkDirty();
    return;
  }
  if (e.type == Type::Escape)
  {
    Escape();
    return;
  }

  const QRect canvas = Canvas();
  const Layout::Point at = Layout::ToGlobal(ToRect(canvas), e.u, e.v);
  const QPointF global(at.x, at.y);
  // A left click on a window's title strip (its close button) is the mirror's own; no popup is
  // open then (a click outside a popup is the popup's).
  if ((e.type == Type::Press || e.type == Type::Release) &&
      e.button == HomePanelEvent::Button::Left && !QApplication::activePopupWidget() &&
      !(e.type == Type::Press && m_grab) && TitleStripClick(e, global))
  {
    MarkDirty();
    return;
  }
  QWidget* target = QApplication::activePopupWidget();
  if (!target)
    target = m_grab ? m_grab.data() : WindowAt(global.toPoint());
  QWindow* win = target ? target->windowHandle() : nullptr;
  if (!win)
    return;
  // The widget's geometry, not the QWindow's: a window kept off the screen never has its QWindow
  // moved.
  const QPointF local = global - QPointF(target->geometry().topLeft());
  const Qt::MouseButton button =
      e.button == HomePanelEvent::Button::Right ? Qt::RightButton : Qt::LeftButton;
  VROffscreen::PointerIn(m_pointer_in, win, local, global);
  const auto move = [&] {
    if (global != m_last_global)
    {
      qt_handleMouseEvent(win, local, global, m_buttons, Qt::NoButton, QEvent::MouseMove,
                          Qt::NoModifier, Timestamp());
      m_last_global = global;
    }
  };
  switch (e.type)
  {
  case Type::Move:
    move();
    break;
  case Type::Press:
    move();
    m_buttons |= button;
    m_grab = target;
    // A click in a window behind another brings it to the front.
    if (target != m_main && IsDialogLike(target) && !m_raised.empty() && m_raised.back() != target)
    {
      target->raise();
      MarkDirty();
    }
    INFO_LOG_FMT(COMMON, "VR home panel: {} press at {:.0f},{:.0f} in {}",
                 button == Qt::RightButton ? "right" : "left", global.x() - canvas.x(),
                 global.y() - canvas.y(), ClassName(target));
    qt_handleMouseEvent(win, local, global, m_buttons, button, QEvent::MouseButtonPress,
                        Qt::NoModifier, Timestamp());
    break;
  case Type::Release:
    move();
    m_buttons &= ~button;
    if (!m_buttons)
      m_grab = nullptr;
    qt_handleMouseEvent(win, local, global, m_buttons, button, QEvent::MouseButtonRelease,
                        Qt::NoModifier, Timestamp());
    break;
  case Type::Wheel:
    move();
    qt_handleWheelEvent(win, local, global, QPoint(), QPoint(0, qRound(e.wheel * 120.0f)),
                        Qt::NoModifier, Qt::NoScrollPhase);
    break;
  default:
    break;
  }
  // A hover that changes something repaints (and so is captured); a plain move must not cost a
  // capture.
  if (e.type != Type::Move)
    MarkDirty();
}
