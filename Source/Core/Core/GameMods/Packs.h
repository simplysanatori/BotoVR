// Copyright 2026 simplysanatori
// SPDX-License-Identifier: GPL-3.0-or-later

// Packs: a catalogue entry with editions (Deluxe X: Purple, Purple Lite, and disc images), Add from
// File and Retro Rewind's own update feed. Ported from KartFrame's kartframe-mods
// (github.com/simplysanatori/KartFrame, runtime/tools/mods/mods_tool.cpp) to Boto VR's catalogue,
// downloads and threads. Private to GameMods and its tests.

#pragma once

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "Common/CommonTypes.h"
#include "Core/GameMods/GameMods.h"

namespace GameMods::Internal
{
struct Entry;

// Where Retro Rewind's server keeps its three lists (upstream's own updater reads the same).
constexpr std::string_view RR_FEED = "https://update.rwfc.net/RetroRewind/";
// Retro Rewind's folder in its download; its version.txt says what is installed.
constexpr std::string_view RR_ROOT = "RetroRewind6";

struct PackEdition
{
  std::string id, name, tooltip;
  std::string entry;  // a riivolution entry; empty for a disc image
  bool disc = false;  // the player's own disc image: no download, Games > Add Folder
  u64 size = 0;       // a disc image's, about

  bool operator==(const PackEdition&) const = default;
};

// catalog/mods.json's native.botovr block.
struct Pack
{
  std::string id, name, link, link_label;
  bool feed = false;  // install {"type": "retro_rewind_feed"}
  std::vector<PackEdition> editions;

  const PackEdition* Find(std::string_view edition) const;
  // The edition whose entry this is, or null.
  const PackEdition* FindEntry(std::string_view entry) const;

  bool operator==(const Pack&) const = default;
};

// The packs of a catalogue's native.botovr block; empty when it has none or a bad one (a bad pack is
// dropped with a warning, the rest stay).
std::vector<Pack> ParsePacks(std::string_view catalog_json);
// The bundled packs, each replaced by a newer list's pack of the same id; the newer list's own packs
// after them. A pack whose editions name no entry of `entries` is left out, and so is an edition
// whose entry is missing.
std::vector<Pack> MergePacks(const std::vector<Pack>& bundled, const std::vector<Pack>& newer,
                             const std::vector<Entry>& entries);

// "6.13.5" -> {6, 13, 5}; a part that is not a number is 0.
std::vector<long> VersionKey(std::string_view text);
// ^\d+(\.\d+)+$
bool IsVersion(std::string_view text);

// Retro Rewind's server: RetroRewindInstall.txt (the full zip), RetroRewindVersion.txt ("<version>
// <url> <name> <folder>" per line) and RetroRewindDelete.txt ("<version> <path>" per line).
struct RrFeed
{
  std::string install;
  std::vector<std::pair<std::string, std::string>> versions;   // oldest first
  std::vector<std::pair<std::string, std::string>> deletions;  // version, path

  std::string Latest() const;
};
// Old addresses are moved to the server's https one. nullopt: no full download named.
std::optional<RrFeed> ParseRrFeed(std::string_view install, std::string_view versions,
                                  std::string_view deletions);
// The newest version of RetroRewindVersion.txt, "" for none.
std::string RrLatest(std::string_view versions);

// One update after `have`: its zip and the paths it deletes, below RR_ROOT only.
struct RrStep
{
  std::string version, url;
  std::vector<std::string> deletions;  // relative to the pack's folder

  bool operator==(const RrStep&) const = default;
};
// Every version newer than `have`, in order, each with the deletions of the versions up to it.
std::vector<RrStep> PlanRrUpdate(const RrFeed& feed, std::string_view have);

// The version in <dir>/RetroRewind6/version.txt, "" when there is none.
std::string ReadRrVersion(const std::string& dir);
// Puts one unpacked update into the pack's folder: its RetroRewind6 folder over the pack's, the
// step's deletions, Riivolution's copy of the XML from the updated one, then version.txt.
// "" or a sentence for the player.
std::string ApplyRrStep(const std::string& dir, const std::string& unpacked, const RrStep& step);

// What the player chose and what is installed, per pack: <User>/GameMods/Packs/<id>.json.
struct PackRecord
{
  struct Installed
  {
    std::string release;  // the entry's version (else updated) when installed; "" from a file
    bool file = false;    // added from the player's own file

    bool operator==(const Installed&) const = default;
  };
  std::string edition;  // chosen; empty: none yet
  std::map<std::string, Installed> installed;  // by edition id

  bool operator==(const PackRecord&) const = default;
};
std::string PackRecordPath(const std::string& pack_id);
PackRecord LoadPackRecord(const std::string& pack_id);
bool SavePackRecord(const std::string& pack_id, const PackRecord& record);

// An entry's release: its version, else its updated date.
std::string EntryRelease(const Entry& entry);

// The edition the pack's row acts on: the chosen one, else the first installed, else the first.
const PackEdition& ChosenEdition(const Pack& pack, const PackRecord& record);

// Add from File takes these here (zip, and 7z and rar where they can be unpacked).
bool IsPackArchiveName(std::string_view name);

// The ID of the game running now, "" for none. Tests set their own (nullopt: the real one).
std::string RunningGameId();
void SetRunningGameForTest(std::optional<std::string> game_id);
// A game whose disc one of the pack's editions is for is running: its files are in use.
bool PackInUse(const Pack& pack, const std::vector<Entry>& entries);

// The Retro Rewind version the server has now ("" until a check), and the check itself.
std::string GetFeedLatest();
void SetFeedLatest(std::string version);
}  // namespace GameMods::Internal
