// Copyright 2016 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "DolphinQt/Config/PropertiesDialog.h"

#include <memory>
#include <optional>

#include <QDialogButtonBox>
#include <QPushButton>
#include <QVBoxLayout>

#include "Core/GameMods/N64Codes.h"
#include "Core/WiiU/WiiUGameInfo.h"
#include "Core/WiiU/WiiUPacks.h"

#include "DiscIO/Enums.h"
#include "DiscIO/N64Rom.h"
#include "DiscIO/Volume.h"

#include "DolphinQt/Config/ARCodeWidget.h"
#include "DolphinQt/Config/ElementsGroupOverrideWidget.h"
#include "DolphinQt/Config/FilesystemWidget.h"
#include "DolphinQt/Config/GameConfigWidget.h"
#include "DolphinQt/Config/GameModsWidget.h"
#include "DolphinQt/Config/GeckoCodeWidget.h"
#include "DolphinQt/Config/GraphicsModListWidget.h"
#include "DolphinQt/Config/VRConfigWidget.h"
#ifdef ENABLE_VR
#include "DolphinQt/Config/VRPatchesWidget.h"
#endif
#include "DolphinQt/Config/InfoWidget.h"
#include "DolphinQt/Config/PatchesWidget.h"
#include "DolphinQt/Config/HideObjectWidget.h"
#include "DolphinQt/Config/ShaderOverrideWidget.h"
#include "DolphinQt/Config/TextureElementOverrideWidget.h"
#include "DolphinQt/Config/VerifyWidget.h"
#include "DolphinQt/QtUtils/WrapInScrollArea.h"

#include "UICommon/GameFile.h"

PropertiesDialog::PropertiesDialog(QWidget* parent, const UICommon::GameFile& game)
    : StackedSettingsWindow{parent}, m_filepath(game.GetFilePath())
{
  setWindowTitle(QStringLiteral("%1: %2 - %3")
                     .arg(QString::fromStdString(game.GetFileName()),
                          QString::fromStdString(game.GetGameID()),
                          QString::fromStdString(game.GetLongName())));

  auto* const info = new InfoWidget(game);
  if (game.GetPlatform() == DiscIO::Platform::WiiU)
  {
    AddWrappedPane(info, tr("Info"));
    const u16 version = game.GetRevision();
    AddPane(new VRConfigWidget(game.GetGameID(),
                               version ? std::optional<u16>(version) : std::nullopt,
                               VRSettingsPage::Console::WiiU),
            tr("VR Config"));
    if (const auto wiiu = WiiU::ReadGameInfo(game.GetFilePath()))
      AddPane(new GameModsWidget(WiiU::GetModsID(wiiu->title_id), version, true), tr("Mods"));
    OnDoneCreatingPanes();
    return;
  }
  if (game.GetPlatform() == DiscIO::Platform::N64)
  {
    // The others are for the GameCube's and the Wii's hardware and code.
    AddWrappedPane(info, tr("Info"));
    const u16 n64_revision = game.GetRevision();
    AddPane(new VRConfigWidget(game.GetGameID(),
                               n64_revision ? std::optional<u16>(n64_revision) : std::nullopt,
                               VRSettingsPage::Console::N64),
            tr("VR Config"));
    const auto rom = DiscIO::ReadN64Rom(game.GetFilePath());
    const std::string mods_id =
        rom ? GameMods::GetN64ModsID(game.GetGameID(), rom->crc1, rom->crc2) : game.GetGameID();
    auto* const cheats = new ARCodeWidget(mods_id, n64_revision, true, true);
    connect(cheats, &ARCodeWidget::OpenGeneralSettings, this,
            &PropertiesDialog::OpenGeneralSettings);
#ifdef USE_RETRO_ACHIEVEMENTS
    connect(cheats, &ARCodeWidget::OpenAchievementSettings, this,
            &PropertiesDialog::OpenAchievementSettings);
#endif  // USE_RETRO_ACHIEVEMENTS
    AddPane(cheats, tr("GameShark Codes"));
    AddPane(new GameModsWidget(mods_id, n64_revision, true), tr("Mods"));
    OnDoneCreatingPanes();
    return;
  }

  auto* const ar = new ARCodeWidget(game.GetGameID(), game.GetRevision());
  auto* const gecko =
      new GeckoCodeWidget(game.GetGameID(), game.GetGameTDBID(), game.GetRevision());
  auto* const patches = new PatchesWidget(game);
  auto* const game_config = new GameConfigWidget(game);
  const auto game_revision = game.GetRevision();
  std::optional<u16> revision;
  if (game_revision != 0)
    revision = game_revision;
  auto* const vr_config = new VRConfigWidget(game.GetGameID(), revision);
  auto* const graphics_mod_list = new GraphicsModListWidget(game);

  connect(gecko, &GeckoCodeWidget::OpenGeneralSettings, this,
          &PropertiesDialog::OpenGeneralSettings);

  connect(ar, &ARCodeWidget::OpenGeneralSettings, this, &PropertiesDialog::OpenGeneralSettings);
#ifdef USE_RETRO_ACHIEVEMENTS
  connect(ar, &ARCodeWidget::OpenAchievementSettings, this,
          &PropertiesDialog::OpenAchievementSettings);
  connect(gecko, &GeckoCodeWidget::OpenAchievementSettings, this,
          &PropertiesDialog::OpenAchievementSettings);
  connect(patches, &PatchesWidget::OpenAchievementSettings, this,
          &PropertiesDialog::OpenAchievementSettings);
#endif  // USE_RETRO_ACHIEVEMENTS

  connect(graphics_mod_list, &GraphicsModListWidget::OpenGraphicsSettings, this,
          &PropertiesDialog::OpenGraphicsSettings);

  // Note: Intentional selective use of AddWrappedPane for a sensible dialog "minimumSize".
  AddWrappedPane(info, tr("Info"));
  AddPane(game_config, tr("Game Config"));
  AddPane(vr_config, tr("VR Config"));
  AddPane(patches, tr("Patches"));
#ifdef ENABLE_VR
  auto* const vr_patches = new VRPatchesWidget(game.GetGameID(), game.GetRevision());
  AddPane(vr_patches, tr("VR Patches"));
#endif
  AddPane(ar, tr("AR Codes"));
  AddPane(gecko, tr("Gecko Codes"));
  AddWrappedPane(graphics_mod_list, tr("Graphics Mods"));

  if (DiscIO::IsDisc(game.GetPlatform()))
  {
    auto* const mods = new GameModsWidget(game.GetGameID(), game.GetRevision());
    AddPane(mods, tr("Mods"));
  }

  auto* const shader_overrides = new ShaderOverrideWidget(game.GetGameID(), revision);
  AddPane(shader_overrides, tr("Shader Overrides"));

  auto* const element_group_overrides =
      new ElementsGroupOverrideWidget(game.GetGameID(), revision);
  AddPane(element_group_overrides, tr("Elements Group Overrides"));

  auto* const texture_element_overrides =
      new TextureElementOverrideWidget(game.GetGameID(), revision);
  AddPane(texture_element_overrides, tr("Texture Element Overrides"));

  auto* const hide_objects = new HideObjectWidget(game.GetGameID(), revision);
  AddPane(hide_objects, tr("Hide Objects"));

  if (game.GetPlatform() != DiscIO::Platform::ELFOrDOL)
  {
    std::shared_ptr<DiscIO::Volume> volume = DiscIO::CreateVolume(game.GetFilePath());
    if (volume)
    {
      auto* const verify = new VerifyWidget(volume);
      AddPane(verify, tr("Verify"));

      if (DiscIO::IsDisc(game.GetPlatform()))
      {
        auto* const filesystem = new FilesystemWidget(volume);
        AddPane(filesystem, tr("Filesystem"));
      }
    }
  }

  connect(this, &QDialog::rejected, graphics_mod_list, &GraphicsModListWidget::SaveToDisk);

  OnDoneCreatingPanes();
}
