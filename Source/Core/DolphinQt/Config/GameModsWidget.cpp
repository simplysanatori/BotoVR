// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "DolphinQt/Config/GameModsWidget.h"

#include <algorithm>
#include <vector>

#include <QCheckBox>
#include <QComboBox>
#include <QFont>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QLabel>
#include <QPainter>
#include <QProgressBar>
#include <QPen>
#include <QPointF>
#include <QPolygonF>
#include <QPushButton>
#include <QRectF>
#include <QScrollArea>
#include <QShowEvent>
#include <QTimer>
#include <QVBoxLayout>

#include "Core/GameMods/N64Codes.h"

#include "DolphinQt/Host.h"
#include "DolphinQt/QtUtils/ClearLayoutRecursively.h"
#include "DolphinQt/QtUtils/DolphinFileDialog.h"
#include "DolphinQt/Settings.h"

namespace
{
// Filled seal with a check mark, in the palette's highlight colour.
class RecommendedBadge final : public QWidget
{
public:
  RecommendedBadge() { setFixedSize(16, 16); }

protected:
  void paintEvent(QPaintEvent*) override
  {
    QPainter painter{this};
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(palette().highlight());
    painter.drawEllipse(QRectF{0.5, 0.5, width() - 1.0, height() - 1.0});

    const QPen pen{palette().highlightedText().color(), 2.0, Qt::SolidLine, Qt::RoundCap,
                   Qt::RoundJoin};
    painter.setPen(pen);
    const qreal w = width();
    const qreal h = height();
    painter.drawPolyline(QPolygonF{{QPointF{w * 0.28, h * 0.52}, QPointF{w * 0.44, h * 0.68},
                                    QPointF{w * 0.72, h * 0.36}}});
  }
};

QString MegabytesText(u64 bytes)
{
  const u64 megabytes = std::max<u64>(1, (bytes + 500000) / 1000000);
  return QString::number(static_cast<qulonglong>(megabytes));
}
}  // namespace

GameModsWidget::GameModsWidget(const std::string& game_id, u16 revision, bool only_mods)
    : m_game_id(game_id), m_revision(revision),
      m_last_phase(GameMods::GetProgress().phase)
{
  m_mods_button = new QPushButton(tr("Mods and Cheats"));
  m_mods_button->setCheckable(true);
  m_textures_button = new QPushButton(tr("Textures"));
  m_textures_button->setCheckable(true);
  auto* const refresh = new QPushButton(tr("Refresh"));

  auto* const top = new QHBoxLayout;
  top->addWidget(m_mods_button);
  top->addWidget(m_textures_button);
  top->addStretch(1);
  top->addWidget(refresh);

  auto* const container = new QWidget;
  m_rows = new QVBoxLayout{container};
  m_scroll = new QScrollArea;
  m_scroll->setWidget(container);
  m_scroll->setWidgetResizable(true);
  m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  m_scroll->setFrameShape(QFrame::NoFrame);

  m_progress_label = new QLabel;
  m_progress_bar = new QProgressBar;
  m_progress_bar->setTextVisible(false);
  auto* const cancel = new QPushButton(tr("Cancel"));
  auto* const progress_row = new QHBoxLayout;
  progress_row->addWidget(m_progress_bar, 1);
  progress_row->addWidget(cancel);
  auto* const progress_layout = new QVBoxLayout;
  progress_layout->setContentsMargins(0, 0, 0, 0);
  progress_layout->addWidget(m_progress_label);
  progress_layout->addLayout(progress_row);
  m_progress_box = new QWidget;
  m_progress_box->setLayout(progress_layout);
  m_progress_box->hide();

  m_error_label = new QLabel;
  m_error_label->setWordWrap(true);
  m_error_label->hide();
  m_changed_label = new QLabel(tr("Changes are for the game's next start."));
  m_changed_label->setWordWrap(true);
  m_changed_label->hide();

  auto* const layout = new QVBoxLayout{this};
  layout->addLayout(top);
  for (QPushButton* const button : {m_mods_button, m_textures_button, refresh})
    button->setHidden(only_mods);
  layout->addWidget(m_scroll, 1);
  layout->addWidget(m_progress_box);
  layout->addWidget(m_error_label);
  layout->addWidget(m_changed_label);

  m_timer = new QTimer{this};
  m_timer->setInterval(250);
  connect(m_timer, &QTimer::timeout, this, [this] { OnTimer(); });

  connect(m_mods_button, &QPushButton::clicked, this,
          [this] { SetList(GameMods::List::Mods); });
  connect(m_textures_button, &QPushButton::clicked, this,
          [this] { SetList(GameMods::List::Textures); });
  connect(refresh, &QPushButton::clicked, this, [this] {
    GameMods::RefreshCatalogAsync();
    QTimer::singleShot(3000, this, [this] { Reload(); });
  });
  connect(cancel, &QPushButton::clicked, this, [] { GameMods::CancelInstall(); });

  SetList(GameMods::List::Mods);
}

void GameModsWidget::showEvent(QShowEvent* event)
{
  QWidget::showEvent(event);
  m_timer->start();
  // Retro Rewind's newest version, once in a while and only when it is installed.
  GameMods::CheckUpdatesAsync();
  // An N64 game's codes have a page of their own, too.
  if (GameMods::ParseN64ModsID(m_game_id))
    Reload();
  OnTimer();
}

void GameModsWidget::hideEvent(QHideEvent* event)
{
  m_timer->stop();
  QWidget::hideEvent(event);
}

void GameModsWidget::SetList(GameMods::List list)
{
  m_list = list;
  m_mods_button->setChecked(list == GameMods::List::Mods);
  m_textures_button->setChecked(list == GameMods::List::Textures);
  Reload();
}

void GameModsWidget::Reload()
{
  ClearLayoutRecursively(m_rows);
  m_serial = GameMods::GetSerial();
  const auto items = GameMods::GetItems(m_list, m_game_id, m_revision);
  for (size_t i = 0; i < items.size(); i++)
  {
    if (i != 0)
    {
      auto* const line = new QFrame;
      line->setFrameShape(QFrame::HLine);
      m_rows->addWidget(line);
    }
    AddRow(items[i]);
  }
  if (items.empty())
  {
    m_rows->addWidget(new QLabel(m_list == GameMods::List::Mods ?
                                     tr("No mods or cheats for this game.") :
                                     tr("No textures for this game.")));
  }
  m_rows->addStretch(1);
}

void GameModsWidget::AddRow(const GameMods::Item& item)
{
  auto* const row = new QWidget;
  auto* const row_layout = new QHBoxLayout{row};
  row_layout->setContentsMargins(0, 6, 0, 6);

  auto* const text = new QVBoxLayout;
  auto* const title = new QHBoxLayout;
  auto* const name = new QLabel(QString::fromStdString(item.name));
  QFont bold = name->font();
  bold.setBold(true);
  name->setFont(bold);
  name->setWordWrap(true);
  title->addWidget(name, 0, Qt::AlignVCenter);
  if (item.recommended)
  {
    auto* const badge = new RecommendedBadge;
    badge->setToolTip(tr("Recommended"));
    title->addWidget(badge, 0, Qt::AlignVCenter);
  }
  else if (item.verified)
  {
    auto* const chip = new QLabel(tr("Verified"));
    chip->setStyleSheet(
        QStringLiteral("QLabel { border: 1px solid palette(mid); border-radius: 3px; "
                       "padding: 0 4px; }"));
    title->addWidget(chip, 0, Qt::AlignVCenter);
  }
  title->addStretch(1);
  text->addLayout(title);

  if (!item.author.empty())
  {
    auto* const author = new QLabel(tr("by %1").arg(QString::fromStdString(item.author)));
    author->setWordWrap(true);
    text->addWidget(author);
  }
  if (!item.notes.empty())
  {
    auto* const notes = new QLabel(QString::fromStdString(item.notes));
    notes->setWordWrap(true);
    text->addWidget(notes);
  }
  if (!item.editions.empty())
    AddPackControls(item, text);
  if (item.state == GameMods::State::On && !item.choices.empty())
    AddChoices(item, text);
  row_layout->addLayout(text, 1);

  auto* const controls = new QVBoxLayout;
  const std::string id = item.id;
  const auto chosen = static_cast<size_t>(std::max(item.edition, 0));
  if (chosen < item.editions.size() && item.editions[chosen].disc)
  {
    // A full disc image is a game of its own: its folder goes in the game list.
    auto* const folder = new QPushButton(tr("Add Folder..."));
    folder->setToolTip(tr("A full disc image: put it in a folder and add the folder to the game list."));
    connect(folder, &QPushButton::clicked, this, [this] {
      const QString dir = DolphinFileDialog::getExistingDirectory(this, tr("Select a Directory"));
      if (!dir.isEmpty())
        Settings::Instance().AddPath(dir);
    });
    controls->addWidget(folder);
  }
  else if (item.state == GameMods::State::LinkOnly)
  {
    auto* const open = new QPushButton(tr("Open Page"));
    const QString homepage = QString::fromStdString(item.homepage);
    connect(open, &QPushButton::clicked, row, [homepage] { Host::OpenPage(homepage); });
    controls->addWidget(open);
  }
  else if (item.state == GameMods::State::Available && item.downloads)
  {
    const QString text_label =
        item.size != 0 ? tr("Download (%1 MB)").arg(MegabytesText(item.size)) : tr("Download");
    auto* const download = new QPushButton(text_label);
    connect(download, &QPushButton::clicked, this, [this, id] {
      if (!GameMods::StartInstall(m_list, m_game_id, id))
        ShowError(tr("Another download is already running."));
      else
        ShowError({});
      OnTimer();
    });
    controls->addWidget(download);
  }
  else
  {
    auto* const on = new QCheckBox(tr("On"));
    on->setChecked(item.state == GameMods::State::On);
    connect(on, &QCheckBox::toggled, this, [this, id](bool enabled) {
      const auto result = GameMods::SetEnabled(m_list, m_game_id, id, enabled);
      if (result.ok)
      {
        ShowError({});
        MarkChanged();
      }
      else
      {
        ShowError(QString::fromStdString(result.error));
      }
      Reload();
    });
    controls->addWidget(on);

    if (item.update)
    {
      auto* const update = new QPushButton(tr("Update"));
      update->setToolTip(item.in_use ?
                             tr(GameMods::PACK_IN_USE) :
                             tr("Gets version %1.").arg(QString::fromStdString(item.update_version)));
      update->setEnabled(!item.in_use);
      connect(update, &QPushButton::clicked, this, [this, id] {
        if (GameMods::IsPackInUse(id))
          ShowError(tr(GameMods::PACK_IN_USE));
        else if (!GameMods::StartInstall(m_list, m_game_id, id))
          ShowError(tr("Another download is already running."));
        else
          ShowError({});
        OnTimer();
      });
      controls->addWidget(update);
    }
    if (item.downloads || !item.editions.empty())
    {
      auto* const remove = new QPushButton(tr("Remove"));
      if (item.in_use)
      {
        remove->setEnabled(false);
        remove->setToolTip(tr(GameMods::PACK_IN_USE));
      }
      connect(remove, &QPushButton::clicked, this, [this, id] {
        const auto result = GameMods::Remove(m_list, m_game_id, id);
        if (result.ok)
        {
          ShowError({});
          MarkChanged();
        }
        else
        {
          ShowError(QString::fromStdString(result.error));
        }
        Reload();
      });
      controls->addWidget(remove);
    }
  }
  controls->addStretch(1);
  row_layout->addLayout(controls);

  m_rows->addWidget(row);
}

void GameModsWidget::AddPackControls(const GameMods::Item& item, QVBoxLayout* text)
{
  const std::string id = item.id;
  auto* const row = new QHBoxLayout;
  if (item.editions.size() > 1)
  {
    row->addWidget(new QLabel(tr("Edition")));
    auto* const edition = new QComboBox;
    for (size_t i = 0; i < item.editions.size(); ++i)
    {
      edition->addItem(QString::fromStdString(item.editions[i].name));
      edition->setItemData(static_cast<int>(i), QString::fromStdString(item.editions[i].tooltip),
                           Qt::ToolTipRole);
    }
    edition->setCurrentIndex(item.edition);
    std::vector<std::string> ids;
    for (const GameMods::Edition& e : item.editions)
      ids.push_back(e.id);
    connect(edition, &QComboBox::currentIndexChanged, this, [this, id, ids](int index) {
      if (index < 0 || static_cast<size_t>(index) >= ids.size())
        return;
      const auto result = GameMods::SetEdition(m_game_id, id, ids[static_cast<size_t>(index)]);
      ShowError(result.ok ? QString{} : QString::fromStdString(result.error));
      // Not from inside the combo box's own signal.
      QTimer::singleShot(0, this, [this] { Reload(); });
    });
    row->addWidget(edition);
  }
  if (item.add_file)
  {
    auto* const add = new QPushButton(tr("Add from File..."));
    const auto chosen = static_cast<size_t>(std::max(item.edition, 0));
    const bool over = chosen < item.editions.size() && item.editions[chosen].installed;
    add->setEnabled(!(item.in_use && over));
    add->setToolTip(item.in_use && over ? tr(GameMods::PACK_IN_USE) :
                                          tr("Installs this edition from a zip you downloaded."));
#if defined(_WIN32)
    const QString filter = tr("Zip Archives (*.zip)");
#else
    const QString filter = tr("Archives (*.zip *.7z *.rar)");
#endif
    connect(add, &QPushButton::clicked, this, [this, id, filter] {
      const QString path = DolphinFileDialog::getOpenFileName(this, tr("Add from File"), {}, filter);
      if (path.isEmpty())
        return;
      if (!GameMods::StartAddFromFile(m_game_id, id, path.toStdString()))
      {
        ShowError(GameMods::IsPackInUse(id) ?
                      tr(GameMods::PACK_IN_USE) :
                      tr("Another install is running, or the file cannot be used."));
      }
      else
        ShowError({});
      OnTimer();
    });
    row->addWidget(add);
  }
  if (!item.link.empty())
  {
    auto* const link = new QPushButton(item.link_label.empty() ?
                                           tr("Open the Download Page") :
                                           QString::fromStdString(item.link_label));
    link->setToolTip(QString::fromStdString(item.link));
    const QString url = QString::fromStdString(item.link);
    connect(link, &QPushButton::clicked, this, [url] { Host::OpenPage(url); });
    row->addWidget(link);
  }
  row->addStretch(1);
  text->addLayout(row);
}

void GameModsWidget::AddChoices(const GameMods::Item& item, QVBoxLayout* text)
{
  auto* const form = new QFormLayout;
  for (const GameMods::Choice& choice : item.choices)
  {
    auto* const box = new QComboBox;
    for (const std::string& option : choice.options)
      box->addItem(QString::fromStdString(option));
    box->setCurrentIndex(choice.chosen);
    connect(box, &QComboBox::currentIndexChanged, this,
            [this, id = item.id, name = choice.name, options = choice.options](int index) {
              if (index < 0 || static_cast<size_t>(index) >= options.size())
                return;
              const auto result =
                  GameMods::SetChoice(m_game_id, id, name, options[static_cast<size_t>(index)]);
              ShowError(result.ok ? QString{} : QString::fromStdString(result.error));
              if (result.ok)
                MarkChanged();
              // The others may depend on it. Not from inside the combo box's own signal.
              QTimer::singleShot(0, this, [this] { Reload(); });
            });
    form->addRow(choice.name.empty() ? tr("Value") : QString::fromStdString(choice.name), box);
  }
  text->addLayout(form);
}

void GameModsWidget::OnTimer()
{
  const GameMods::Progress progress = GameMods::GetProgress();
  const bool active = progress.phase == GameMods::Progress::Phase::Downloading ||
                      progress.phase == GameMods::Progress::Phase::Unpacking;
  if (active)
  {
    const QString name = QString::fromStdString(progress.name);
    const bool unpacking = progress.phase == GameMods::Progress::Phase::Unpacking;
    // Always a number: 0% until the first one.
    const int percent = progress.Percent();
    m_progress_bar->setRange(0, 100);
    m_progress_bar->setValue(percent);
    const QString percent_text = QString::number(percent);
    m_progress_label->setText(unpacking ? tr("Unpacking %1: %2%").arg(name, percent_text) :
                                          tr("Downloading %1: %2%").arg(name, percent_text));
  }
  m_progress_box->setVisible(active);
  // An update check or the catalogue's refresh finished.
  if (!active && progress.phase == m_last_phase && GameMods::GetSerial() != m_serial)
    Reload();

  if (progress.phase == m_last_phase)
    return;
  m_last_phase = progress.phase;

  switch (progress.phase)
  {
  case GameMods::Progress::Phase::Done:
    if (!GameMods::IsListDownload(progress.id))
      MarkChanged();
    Reload();
    break;
  case GameMods::Progress::Phase::Failed:
    ShowError(QString::fromStdString(progress.error));
    Reload();
    break;
  case GameMods::Progress::Phase::Cancelled:
    Reload();
    break;
  default:
    break;
  }
}

void GameModsWidget::ShowError(const QString& text)
{
  m_error_label->setText(text);
  m_error_label->setVisible(!text.isEmpty());
}

void GameModsWidget::MarkChanged()
{
  m_changed_label->show();
}
