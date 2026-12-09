// Copyright 2026 AzaharVR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "DolphinQt/UpdatePrompt.h"

#include <string>

#include <QApplication>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QMessageBox>
#include <QMetaObject>
#include <QPointer>
#include <QProgressDialog>
#include <QPushButton>
#include <QTimer>
#include <QUrl>
#include <QWidget>

#include "Common/OpenPage.h"
#include "Core/Core.h"
#include "Core/SelfUpdate/SelfUpdate.h"
#include "Core/System.h"

#include "DolphinQt/Settings.h"

namespace UpdatePrompt
{
namespace
{
QString Tr(const char* text)
{
  return QCoreApplication::translate("UpdatePrompt", text);
}

void OpenReleasePage()
{
  // Only this project's release page.
  const std::string page = SelfUpdate::GetReleasePage();
  if (!SelfUpdate::IsReleasePageUrl(page))
    return;
  // In Steam's browser in Game Mode, as the VR menu's links (Common/OpenPage).
  if (Common::OpenPage::Open(page) == Common::OpenPage::Opener::Nothing)
    QDesktopServices::openUrl(QUrl(QString::fromStdString(page)));
}

void ShowFailure(QWidget* window, SelfUpdate::Failure failure)
{
  QMessageBox::warning(window, Tr("Update Failed"),
                       failure == SelfUpdate::Failure::NotInstalled ?
                           Tr("Could not extract or apply the update package.") :
                           Tr("Could not download or verify the update package."));
}

// Until the update is ready, it fails, or Cancel. Ready: Boto VR closes and it is installed
// (SelfUpdate::Shutdown).
void Download(QWidget* window)
{
  // Press is Update or Cancel by the phase: the VR menu may have started it meanwhile.
  if (SelfUpdate::GetView().phase != SelfUpdate::Phase::Available ||
      SelfUpdate::Press() != SelfUpdate::Pressed::Started)
  {
    return;
  }
  const u32 failures = SelfUpdate::GetView().failures;

  auto* box = new QProgressDialog(Tr("Downloading Update · 0%"), Tr("Cancel"), 0, 100, window);
  box->setAttribute(Qt::WA_DeleteOnClose);
  box->setWindowTitle(Tr("Update Available"));
  box->setWindowModality(Qt::WindowModal);
  box->setMinimumDuration(0);
  box->setAutoClose(false);
  box->setAutoReset(false);
  box->setValue(0);

  auto* timer = new QTimer(box);
  QObject::connect(box, &QProgressDialog::canceled, box, [box, timer] {
    timer->stop();
    // Cancel: the download stops and the update is offered again. Only while it runs: Press on
    // an update offered again would start it.
    switch (SelfUpdate::GetView().phase)
    {
    case SelfUpdate::Phase::Downloading:
    case SelfUpdate::Phase::Verifying:
    case SelfUpdate::Phase::Extracting:
      SelfUpdate::Press();
      break;
    default:
      break;
    }
    box->close();
  });
  QObject::connect(timer, &QTimer::timeout, box, [box, timer, window, failures] {
    const SelfUpdate::View view = SelfUpdate::GetView();
    const QString percent = QStringLiteral(" · %1%").arg(view.percent);
    switch (view.phase)
    {
    case SelfUpdate::Phase::Downloading:
      box->setLabelText(Tr("Downloading Update") + percent);
      break;
    case SelfUpdate::Phase::Verifying:
      box->setLabelText(Tr("Verifying Update") + percent);
      break;
    case SelfUpdate::Phase::Extracting:
      box->setLabelText(Tr("Extracting Update") + percent);
      break;
    case SelfUpdate::Phase::Ready:
      timer->stop();
      box->setValue(100);
      box->close();
      // As Azahar VR's: Boto VR closes so that the update goes in.
      if (window)
        window->close();
      QCoreApplication::quit();
      return;
    default:
      timer->stop();
      box->close();
      if (view.failures != failures)
        ShowFailure(window, view.failure);
      return;
    }
    box->setValue(view.percent);
  });
  timer->start(250);
  box->show();
}

void Prompt(QWidget* window)
{
  const SelfUpdate::View view = SelfUpdate::GetView();
  if (view.phase != SelfUpdate::Phase::Available || view.home_only)
    return;
  // As Azahar VR's: not over a game or a window that is not on screen; dropped for this run (the
  // VR menu's Games tab still has it).
  if (Settings::Instance().IsBatchModeEnabled() || !window->isVisible() || window->isMinimized() ||
      Core::GetState(Core::System::GetInstance()) != Core::State::Uninitialized ||
      QApplication::activeModalWidget())
  {
    return;
  }

  QMessageBox box(window);
  box.setWindowTitle(Tr("Update Available"));
  box.setIcon(QMessageBox::Information);
  box.setText(Tr("Update %1 for Boto VR is available.\nYou have version %2.")
                  .arg(QString::fromStdString(view.version),
                       QString::fromUtf8(SelfUpdate::GetCurrentVersion().data(),
                                         SelfUpdate::GetCurrentVersion().size())));
  const bool install = view.method == SelfUpdate::Method::Install;
  QPushButton* update = install ? box.addButton(Tr("Update"), QMessageBox::AcceptRole) : nullptr;
  QPushButton* github = box.addButton(Tr("Open GitHub"), QMessageBox::ActionRole);
  QPushButton* later = box.addButton(Tr("Not Now"), QMessageBox::RejectRole);
  box.setDefaultButton(install ? update : github);
  box.setEscapeButton(later);
  box.exec();

  if (update && box.clickedButton() == update)
    Download(window);
  else if (box.clickedButton() == github)
    OpenReleasePage();
}
}  // namespace

void Start(QWidget* window)
{
  if (!SelfUpdate::IsAvailable())
    return;
  QPointer<QWidget> target(window);
  // Its thread calls back once it knows; the prompt is on the GUI thread. qApp outlives the
  // check: SelfUpdate::Shutdown waits for it after the event loop.
  SelfUpdate::Check([target] {
    QMetaObject::invokeMethod(
        qApp,
        [target] {
          if (target)
            Prompt(target);
        },
        Qt::QueuedConnection);
  });
}
}  // namespace UpdatePrompt
