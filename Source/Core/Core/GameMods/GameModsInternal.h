// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// Private to GameMods and its tests.

#pragma once

#include <atomic>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "Common/CommonTypes.h"
#include "Core/GameMods/GameMods.h"
#include "DiscIO/RiivolutionParser.h"

namespace GameMods::Internal
{
struct Source
{
  std::string type;  // github_release, gamebanana, gdrive, gdrive_folder, https, ...
  std::string repo, tag, asset_pattern;
  std::string file_pattern, folder_id, file_id, url;
  u64 mod = 0;

  // Can it be downloaded here (and not only opened in a browser)?
  bool Downloadable() const;
};

struct Setting
{
  std::string section, key, value;
};

// One Riivolution option a catalogue entry switches on: section and option as the XML names them,
// choice 1-based (0 is off).
struct RiivolutionOption
{
  std::string section, option;
  u32 choice = 0;

  bool operator==(const RiivolutionOption&) const = default;
};

struct Entry
{
  List list = List::Mods;
  std::string id, name, title, author, homepage, notes, category, version, updated;
  std::vector<std::string> game_ids;
  std::vector<u16> revisions;
  bool verified = false;
  bool recommended = false;
  // mods
  std::string kind, code_type, code_name, xml;
  std::vector<std::string> lines;
  std::vector<Setting> settings;
  std::vector<RiivolutionOption> riivolution_options;
  // riivolution and textures
  std::vector<Source> parts;  // one for riivolution
  u64 size = 0;
  std::string sha256, layout;
  // rom_patch: the patch among the unpacked files. That and gameshark: the ROMs it is for
  // (GetN64ModsID)
  std::string file;
  std::vector<std::string> rom_ids;

  bool Downloads() const;
  bool LinkOnly() const;
};

// Bad entries are dropped with a warning. nullopt: not a catalogue of schema 1.
std::optional<std::vector<Entry>> ParseCatalog(List list, std::string_view json);
// N64 games have a list of their own, github.com/simplysanatori/n64-game-fixes (its AGENTS.md has
// the format). Only the ROM patches that can be downloaded and the GameShark codes are taken from
// it.
std::optional<std::vector<Entry>> ParseN64Catalog(std::string_view json);
// The shipped catalogue, or the cached one when it parses and is not older. The N64 mods are with
// the others: no ID of an N64 game is one of a disc.
std::vector<Entry> LoadEntries(List list);
// The release of github.com/cemu-project/cemu_graphic_packs (CC0) that this version of Boto takes.
const Entry& GetGraphicPacksEntry();
// The download of GetMissingN64CodeFiles, or nothing when they are all here.
std::optional<Entry> GetN64CodesEntry(const std::string& mods_id);
bool HasGraphicPacks();
void ResetCatalogCache();
std::string CatalogCachePath(List list);

bool GlobMatch(std::string_view pattern, std::string_view text);
// "a/b" from "a\\b/./b"; nullopt for "..", absolute and empty names.
std::optional<std::string> SafeRelativePath(std::string_view name);

std::string SpaceError(u64 needed);

// Everything below returns "" or a sentence for the player.
// Unpacks a zip into the empty folder dir. Refuses unsafe names and links. `progress`: bytes
// written and all of them, now and then.
std::string ExtractZip(const std::string& zip, const std::string& dir, const std::atomic_bool& cancel,
                       const std::function<void(u64, u64)>& progress = {});
// zip itself, 7z and rar with bsdtar (no progress for those) or libarchive (Windows and Android).
std::string ExtractArchive(const std::string& archive, const std::string& dir,
                           const std::atomic_bool& cancel,
                           const std::function<void(u64, u64)>& progress = {});
// Turns an unpacked texture pack into Load/Textures/<id>: wrapper folders dropped, every gameids
// file off. dir is on the same disk as the target.
// Unpacked separate archives into one folder, later files winning.
std::string MergeParts(const std::vector<std::string>& dirs, const std::string& out, bool drop_wrappers);
std::string FinishTexturePack(const std::string& unpacked, const Entry& entry);
std::string FinishRiivolution(const std::string& unpacked, const Entry& entry);
std::string FinishRomPatch(const std::string& unpacked, const Entry& entry);
std::string FinishGraphicPacks(const std::string& unpacked, const Entry& entry);

std::string TextureDir(const std::string& id);
std::string RiivolutionDir(const std::string& id);
// Where the files of a Riivolution mod or a ROM patch are.
std::string ModDir(const Entry& entry);
// Where an install on this disk may be unpacked, next to its target.
std::string WorkDir(List list, const std::string& id);

// The one XML of an unpacked mod that the entry's path pattern names, relative; "" if none.
std::string FindXml(const std::string& dir, const std::string& pattern);
// Guards the game INIs and state files; the worker takes it to switch an install on.
std::mutex& StateMutex();

// Called by the worker once the files are in place.
Result SetEnabledLocked(List list, const std::string& game_id, const Entry& entry, bool enabled);

// The enabled Riivolution mods of a game: XML path and the options it was switched on with.
struct EnabledRiivolution
{
  std::string xml;
  std::vector<RiivolutionOption> options;
};
std::vector<EnabledRiivolution> GetEnabledRiivolution(const std::string& game_id);

// Riivolution patches of the enabled mods, for the boot.
std::vector<DiscIO::Riivolution::Patch> GetRiivolutionPatches(const std::string& game_id,
                                                              std::optional<u16> revision,
                                                              std::optional<u8> disc_number);

struct EnabledRomPatch
{
  std::string id, name, path;
  std::vector<std::string> rom_ids;
};
// `id`: that one, on or off, or none when it is empty.
std::optional<EnabledRomPatch> GetEnabledRomPatch(const std::string& game_id,
                                                  const std::optional<std::string>& id = {});

// Where the file of a source is and how big (a network call).
std::string ResolveSource(const Source& source, std::string* url, u64* size);

// Moves the content of from into to; where both have a folder they are merged, files of from win.
void MergeTree(const std::string& from, const std::string& to);

// What the worker does with an entry.
struct Job
{
  enum class Kind
  {
    Install,  // download, unpack, switch on
    Update,   // a pack's newer version; its On or Off stays
    AddFile,  // the player's own archive in place of the download
  };
  Kind kind = Kind::Install;
  Entry entry;
  std::string game_id;
  // A pack's: its id, the edition, and the entries of its other editions (switched off when this
  // one is switched on).
  std::string pack_id, edition_id;
  std::vector<std::string> siblings;
  std::string file;  // AddFile
};

// The worker (Install.cpp).
bool StartWorker(const Entry& entry, const std::string& game_id);
bool StartWorker(const Job& job);
void StopWorkers();
void BumpSerial();

// Packs (Packs.cpp) and what they need of the per-game state (GameMods.cpp).
struct Pack;
// The bundled packs as the floor, the fetched list's over them.
std::vector<Pack> LoadPacks();
// Whether a Riivolution entry is switched on for a game. StateMutex held.
bool RiivolutionOnLocked(const std::string& game_id, const std::string& entry_id);
const Pack* FindPack(const std::vector<Pack>& packs, std::string_view id);
// Whether the list shows this entry as an edition of a pack instead.
bool InPack(const std::vector<Pack>& packs, std::string_view entry_id);
// The packs' items for a game. StateMutex held.
std::vector<Item> PackItemsLocked(const std::vector<Pack>& packs, const std::vector<Entry>& entries,
                                  const std::string& game_id, u16 revision);
Result SetPackEnabledLocked(const Pack& pack, const std::vector<Entry>& entries,
                            const std::string& game_id, bool enabled);
Result RemovePackLocked(const Pack& pack, const std::vector<Entry>& entries,
                        const std::string& game_id);
bool StartPackInstall(const Pack& pack, const std::vector<Entry>& entries,
                      const std::string& game_id);
bool StartPackFile(const Pack& pack, const std::vector<Entry>& entries, const std::string& game_id,
                   const std::string& path);
Result SetPackEdition(const Pack& pack, const std::string& edition_id);
// One edition on for a game and the others off, or it off. StateMutex held.
Result SetEditionEnabledLocked(const Entry& entry, const std::vector<std::string>& siblings,
                               const std::string& game_id, bool enabled);
// After the worker: what is installed. StateMutex held.
void RecordPackInstall(const Job& job);
}  // namespace GameMods::Internal
