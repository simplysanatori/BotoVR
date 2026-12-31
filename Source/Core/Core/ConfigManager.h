// Copyright 2008 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "Common/CommonTypes.h"

namespace Common
{
class IniFile;
}

namespace Core
{
class CPUThreadGuard;
class System;
}  // namespace Core

namespace DiscIO
{
struct N64Rom;
enum class Language;
enum class Platform;
enum class Region;
struct Partition;
class Volume;
}  // namespace DiscIO

namespace IOS::ES
{
class TMDReader;
}  // namespace IOS::ES

struct BootParameters;

namespace WiiU
{
struct GameInfo;
}

static constexpr std::string_view DEFAULT_GAME_ID = "00000000";

struct SConfig
{
  // Settings
  bool bBootToPause = false;

  bool bJITNoBlockCache = false;
  bool bJITNoBlockLinking = false;

  bool bCopyWiiSaveNetplay = true;

  DiscIO::Region m_region;

  // files
  std::string m_strBootROM;
  std::string m_strSRAM;
  std::string m_debugger_game_id;

  // TODO: remove this as soon as the ticket view hack in IOS/ES/Views is dropped.
  bool m_disc_booted_from_game_list = false;

  const std::string GetGameID() const;
  const std::string GetGameTDBID() const;
  const std::string GetGameIDElfDol() const;

  // Returns a preference ordered list of ids to try for texture loading.
  // If launched via elf/dol, returns {elfdolid-gameid, gameid}. Otherwise returns {gameid}.
  const std::vector<std::string> GetGameIDsForTextures() const;

  // Returns the single most-preferred id from GetGameIDsForTextures(); see that function for
  // the full priority order.
  const std::string GetGameIDForTextures() const;

  const std::string GetTitleName() const;
  const std::string GetTitleDescription() const;
  u64 GetTitleID() const;
  u16 GetRevision() const;
  u32 GetSimulatedMemorySize() const;
  void ResetRunningGameMetadata();
  void SetRunningGameMetadata(const DiscIO::Volume& volume, const DiscIO::Partition& partition);
  void SetRunningGameMetadata(const IOS::ES::TMDReader& tmd, DiscIO::Platform platform);
  void SetRunningGameMetadata(const std::string& game_id);
  void SetRunningGameMetadata(const DiscIO::N64Rom& rom, std::string_view file_name);
  void SetRunningGameMetadata(const WiiU::GameInfo& info);
  // The running game as GameMods knows it.
  std::string GetModsID() const;

  void SetElfDolID(const std::string& game_id);

  // Triggered when Dolphin loads a title directly
  // Reloads title-specific map files, patches, etc.
  static void OnTitleDirectlyBooted(const Core::CPUThreadGuard& guard);

  // Direct title change from ES (Wii system)
  // Wii titles will still hit OnTitleDirectlyBooted
  // but GC titles will never see this call
  static void OnESTitleChanged();

  void LoadDefaults();
  static std::string MakeGameID(std::string_view file_name);
  bool SetPathsAndGameMetadata(Core::System& system, const BootParameters& boot);
  DiscIO::Language GetCurrentLanguage(bool wii) const;
  DiscIO::Language GetLanguageAdjustedForRegion(bool wii, DiscIO::Region region) const;
  std::string GetGameTDBImageRegionCode(bool wii, DiscIO::Region region) const;

  Common::IniFile LoadDefaultGameIni() const;
  Common::IniFile LoadLocalGameIni() const;
  Common::IniFile LoadGameIni() const;
  void ReloadGameVRConfigOverrides();

  // The running game's VR settings (GameSettingsVR), by key. It has one from any of its files, or
  // one of its own in the player's file for this game only.
  bool HasGameVRSetting(const std::string& key) const;
  bool HasOwnGameVRSetting(const std::string& key) const;
  // Its value on the CurrentRun layer is the game's from now on.
  void MarkGameVRSetting(const std::string& key);
  void SaveGameVRSetting(const std::string& key, const std::string& value);
  // The value that its other files give it. Without one it is not the game's any more, and what is
  // on the CurrentRun layer is the caller's to delete.
  std::optional<std::string> RemoveGameVRSetting(const std::string& key);

  static Common::IniFile LoadDefaultGameIni(std::string_view id, std::optional<u16> revision);
  static Common::IniFile LoadLocalGameIni(std::string_view id, std::optional<u16> revision);
  static Common::IniFile LoadGameIni(std::string_view id, std::optional<u16> revision);

  SConfig(const SConfig&) = delete;
  SConfig& operator=(const SConfig&) = delete;
  SConfig(SConfig&&) = delete;
  SConfig& operator=(SConfig&&) = delete;

  // Save settings
  void SaveSettings();

  // Load settings
  void LoadSettings();

  static void ResetAllSettings();

  // Return the permanent and somewhat globally used instance of this struct
  static SConfig& GetInstance() { return (*m_Instance); }
  static void Init();
  static void Shutdown();

private:
  SConfig();
  ~SConfig();

  static void ReloadTextures(Core::System& system);

  void SetRunningGameMetadata(const std::string& game_id, const std::string& gametdb_id,
                              u64 title_id, u16 revision, DiscIO::Region region,
                              u32 simulated_memory_size);

  static SConfig* m_Instance;
  mutable std::recursive_mutex m_metadata_lock;

  std::string m_game_id;
  std::string m_game_id_elf_dol;
  std::string m_gametdb_id;
  std::string m_title_name;
  std::string m_title_description;
  u64 m_title_id;
  u64 m_wiiu_title_id = 0;    // of the last Wii U game
  std::string m_n64_mods_id;  // of the last N64 game
  u16 m_revision;
  // Memory size requested by game's header.
  u32 m_simulated_memory_size;
};
