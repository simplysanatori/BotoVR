// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "Common/CommonTypes.h"

// Mods, patches, cheats and texture packs from a catalogue
// (github.com/simplysanatori/gc-wii-game-fixes; its AGENTS.md has the format). The catalogue ships
// in Sys/GameMods/{mods,textures}.json; a newer one is fetched into the cache only when asked for.
// Nothing is rehosted: packs and mods come from where their authors keep them.
//
// Every function is safe from any thread. Nothing blocks on the network: downloads run on one worker
// thread and are watched with GetProgress(). Reading and switching do touch the disk, so the VR
// pacing thread must not call them directly (VrUi takes a snapshot from a host job).
namespace GameMods
{
enum class List
{
  Mods,
  Textures,
};

enum class State
{
  Available,  // not installed (codes and settings are never downloaded: they are on or off)
  Off,        // here, not used
  On,         // used from the game's next start
  LinkOnly,   // only a page to open in a browser
};

// One edition of a pack (Deluxe X: Purple, Purple Lite...).
struct Edition
{
  std::string id;
  std::string name;
  std::string tooltip;
  u64 size = 0;            // bytes to download, or a disc image's
  bool downloads = false;  // from the catalogue
  bool disc = false;       // the player's own disc image: it is a game, not a pack
  bool installed = false;

  bool operator==(const Edition&) const = default;
};

// What an item that is On can be set to: a graphic pack has one or several, each of its own.
struct Choice
{
  std::string name;  // may be empty
  std::vector<std::string> options;
  int chosen = 0;

  bool operator==(const Choice&) const = default;
};

struct Item
{
  std::string id;
  std::string name;
  std::string author;
  std::string notes;
  std::string homepage;
  std::string category;  // "widescreen", "fix"...; "textures"
  std::string group;     // "Player 1", whose items are together, named "Player 1: Infinite Health"
  std::string version;
  std::string updated;  // "2026-11" or "2026-11-24"
  u64 size = 0;         // bytes to download, 0 unknown or none
  bool verified = false;
  bool recommended = false;
  bool downloads = false;  // switching it on first needs a download
  State state = State::Available;
  // A pack (Packs.h): its editions, the chosen one, which the rest of the item describes.
  std::vector<Edition> editions;
  int edition = 0;
  std::vector<Choice> choices;
  std::string link;        // a page for what cannot be downloaded here
  std::string link_label;  // its button
  bool add_file = false;   // the player's own zip can be added
  bool update = false;     // installed, and a newer version is there
  // A game this pack is for is running: no Update, Remove or Add from File over its files.
  bool in_use = false;
  std::string installed_version;  // when known
  std::string update_version;

  bool operator==(const Item&) const = default;
};

// `game_id` here and below: a disc's, GetN64ModsID's or WiiU::GetModsID's. The mods of a Wii U game
// are Cemu's graphic packs, and before them their download while it is not here. Those of an N64
// game are also its GameShark codes (N64Codes.h), and the download of more.

// What the list holds for a game, best first: recommended, verified, then by name. Entries for other
// revisions of the disc are left out.
std::vector<Item> GetItems(List list, const std::string& game_id, u16 revision);
// A download that only adds items to the list (an N64 game's codes, Cemu's graphic packs): nothing
// about the game changes by it.
bool IsListDownload(const std::string& id);

struct Result
{
  bool ok = false;
  std::string error;  // one sentence for the player
};

// Codes and settings go to the user's game INI (codes switch the game's cheats on as well), packs to
// Load/Textures, Riivolution mods to Load/Riivolution. Switching off undoes exactly that: anything
// the player set themselves is put back as it was. All of it is for the game's next start.
Result SetEnabled(List list, const std::string& game_id, const std::string& id, bool enabled);
// One of Item::choices, for the game's next start.
Result SetChoice(const std::string& game_id, const std::string& id, const std::string& choice,
                 const std::string& option);
// Off, and its files gone.
Result Remove(List list, const std::string& game_id, const std::string& id);

// Downloads, unpacks and switches on. False while another download runs. A pack's installed edition
// with a newer version is updated instead (its On or Off stays).
bool StartInstall(List list, const std::string& game_id, const std::string& id);
// A pack: the edition its row acts on from now on (saved per pack). Writes a file.
Result SetEdition(const std::string& game_id, const std::string& pack_id,
                  const std::string& edition_id);
// A pack's chosen edition from the player's own archive, which is left where it is. False while
// another download runs or when the pack takes no file.
bool StartAddFromFile(const std::string& game_id, const std::string& pack_id, const std::string& path);
// Whether Add from File takes a file of this name here (zip; 7z and rar where they can be unpacked).
bool IsPackFileName(const std::string& name);
// A pack's files are being read by the running game (Item::in_use, at this moment).
bool IsPackInUse(const std::string& pack_id);
// Why Update, Remove and Add from File are refused while it is.
inline constexpr const char* PACK_IN_USE = "Stop the game first, as it reads these files.";
void CancelInstall();

struct Progress
{
  enum class Phase
  {
    Idle,
    Downloading,
    Unpacking,
    Done,
    Failed,
    Cancelled,
  };

  Phase phase = Phase::Idle;
  std::string id;
  std::string name;
  u64 bytes_done = 0;
  u64 bytes_total = 0;  // 0 unknown
  int percent = -1;     // of the whole job when it has several steps; -1: from the bytes
  std::string error;    // Failed: one sentence for the player

  // 0-100: 0 until the first value.
  int Percent() const;

  bool operator==(const Progress&) const = default;
};
Progress GetProgress();

// Fetches the catalogue into the cache in the background (one GET per list). Progress is not shown;
// a later GetItems has the new one. Does nothing within 10 minutes of the last one.
void RefreshCatalogAsync();

// Asks Retro Rewind's server for its newest version (one small GET) when a pack from it is
// installed, in the background. Does nothing within 10 minutes of the last one.
void CheckUpdatesAsync();
// Changes when a list may have changed under the caller (a new catalogue, an update check).
u32 GetSerial();

// The Riivolution XML files switched on for a game, for the boot (BootCore).
std::vector<std::string> GetEnabledRiivolutionXmls(const std::string& game_id);

// Joins the worker thread (UICommon::Shutdown).
void Shutdown();
}  // namespace GameMods
