// Copyright 2026 simplysanatori
// SPDX-License-Identifier: GPL-3.0-or-later

// Ported from KartFrame's kartframe-mods (github.com/simplysanatori/KartFrame,
// runtime/tools/mods/mods_tool.cpp, 1.1.0): the packs and their editions (ParsePack, FindEdition),
// the version order (VersionKey, IsVersion), Retro Rewind's feed (FetchRrFeed, GetRetroRewind) and the
// Update rule of Status. Boto VR's catalogue, downloads, folders and threads in place of KartFrame's.

#include "Core/GameMods/Packs.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <optional>
#include <set>
#include <tuple>

#include <picojson.h>

#include "Common/CommonPaths.h"
#include "Common/FileUtil.h"
#include "Common/JsonUtil.h"
#include "Common/Logging/Log.h"
#include "Common/StringUtil.h"

#include "Core/ConfigManager.h"
#include "Core/Core.h"
#include "Core/GameMods/GameModsInternal.h"
#include "Core/System.h"

namespace fs = std::filesystem;

namespace GameMods::Internal
{
namespace
{
constexpr std::string_view RR_OLD_HOST = "http://update.rwfc.net:8000/";
constexpr std::string_view RR_NEW_HOST = "https://update.rwfc.net/";

std::string Str(const picojson::object& o, const char* key)
{
  const auto it = o.find(key);
  return it != o.end() && it->second.is<std::string>() ? it->second.get<std::string>() : "";
}

bool IdOk(std::string_view id)
{
  return !id.empty() && id.size() <= 40 && std::ranges::all_of(id, [](char c) {
           return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
         });
}

std::string Strip(std::string_view s)
{
  return std::string(StripWhitespace(s));
}

std::vector<std::string> Lines(std::string_view text)
{
  std::vector<std::string> out;
  for (std::string& line : SplitString(std::string(text), '\n'))
  {
    if (!line.empty() && line.back() == '\r')
      line.pop_back();
    out.push_back(std::move(line));
  }
  return out;
}

std::string ReplaceAll(std::string s, std::string_view from, std::string_view to)
{
  for (size_t at = 0; (at = s.find(from, at)) != std::string::npos; at += to.size())
    s.replace(at, from.size(), to);
  return s;
}

std::optional<Pack> ParsePack(const picojson::value& value, std::string* why)
{
  if (!value.is<picojson::object>())
  {
    *why = "not an object";
    return std::nullopt;
  }
  const auto& o = value.get<picojson::object>();
  static const std::set<std::string> fields = {"id", "name", "install", "link", "link_label",
                                               "editions"};
  for (const auto& [key, _] : o)
  {
    if (!fields.contains(key))
    {
      *why = "unknown field " + key;
      return std::nullopt;
    }
  }
  Pack pack;
  pack.id = Str(o, "id");
  pack.name = Str(o, "name");
  pack.link = Str(o, "link");
  pack.link_label = Str(o, "link_label");
  if (!IdOk(pack.id) || pack.name.empty() || pack.name.size() > 48)
  {
    *why = "id or name";
    return std::nullopt;
  }
  if (!pack.link.empty() &&
      (!pack.link.starts_with("https://") || pack.link.find_first_of(" \t\r\n") != std::string::npos))
  {
    *why = "link";
    return std::nullopt;
  }
  if (const auto it = o.find("install"); it != o.end())
  {
    if (!it->second.is<picojson::object>() || it->second.get<picojson::object>().size() != 1 ||
        Str(it->second.get<picojson::object>(), "type") != "retro_rewind_feed")
    {
      *why = "install";
      return std::nullopt;
    }
    pack.feed = true;
  }
  const auto editions = o.find("editions");
  if (editions == o.end() || !editions->second.is<picojson::array>())
  {
    *why = "editions";
    return std::nullopt;
  }
  std::set<std::string> ids;
  for (const auto& v : editions->second.get<picojson::array>())
  {
    if (!v.is<picojson::object>())
      continue;
    const auto& eo = v.get<picojson::object>();
    PackEdition e;
    e.id = Str(eo, "id");
    e.name = Str(eo, "name");
    e.tooltip = Str(eo, "tooltip");
    e.entry = Str(eo, "entry");
    e.disc = Str(eo, "format") == "disc";
    if (const auto size = ReadNumericFromJson<u64>(eo, "size"))
      e.size = *size;
    // An edition that cannot be read is left out, as KartFrame does.
    if (!IdOk(e.id) || e.name.empty() || e.name.size() > 32 || !ids.insert(e.id).second ||
        e.disc == !e.entry.empty())
    {
      continue;
    }
    pack.editions.push_back(std::move(e));
  }
  if (pack.editions.empty() || (pack.feed && pack.editions.size() != 1))
  {
    *why = "editions";
    return std::nullopt;
  }
  return pack;
}

std::mutex s_feed_mutex;
std::string s_feed_latest;
std::mutex s_running_mutex;
std::optional<std::string> s_running_for_test;
}  // namespace

std::string RunningGameId()
{
  {
    std::lock_guard lock{s_running_mutex};
    if (s_running_for_test)
      return *s_running_for_test;
  }
  if (Core::IsUninitialized(Core::System::GetInstance()))
    return {};
  return SConfig::GetInstance().GetGameID();
}

void SetRunningGameForTest(std::optional<std::string> game_id)
{
  std::lock_guard lock{s_running_mutex};
  s_running_for_test = std::move(game_id);
}

const PackEdition* Pack::Find(std::string_view edition) const
{
  const auto it = std::ranges::find(editions, edition, &PackEdition::id);
  return it == editions.end() ? nullptr : &*it;
}

const PackEdition* Pack::FindEntry(std::string_view entry) const
{
  if (entry.empty())
    return nullptr;
  const auto it = std::ranges::find(editions, entry, &PackEdition::entry);
  return it == editions.end() ? nullptr : &*it;
}

std::vector<Pack> ParsePacks(std::string_view catalog_json)
{
  picojson::value root;
  const char* begin = catalog_json.data();
  if (!picojson::parse(root, begin, begin + catalog_json.size()).empty() || !root.is<picojson::object>())
    return {};
  const auto& o = root.get<picojson::object>();
  const auto native = o.find("native");
  if (native == o.end() || !native->second.is<picojson::object>())
    return {};
  const auto& no = native->second.get<picojson::object>();
  const auto block = no.find("botovr");
  if (block == no.end() || !block->second.is<picojson::object>())
    return {};
  const auto& bo = block->second.get<picojson::object>();
  const auto schema = bo.find("schema");
  const auto list = bo.find("packs");
  if (schema == bo.end() || !schema->second.is<double>() || schema->second.get<double>() != 1 ||
      list == bo.end() || !list->second.is<picojson::array>())
  {
    return {};
  }
  std::vector<Pack> packs;
  std::set<std::string> ids;
  for (const auto& v : list->second.get<picojson::array>())
  {
    std::string why;
    auto pack = ParsePack(v, &why);
    if (pack && !ids.insert(pack->id).second)
    {
      why = "id used twice";
      pack.reset();
    }
    if (!pack)
    {
      WARN_LOG_FMT(COMMON, "GameMods: pack '{}' dropped: {}",
                   v.is<picojson::object>() ? Str(v.get<picojson::object>(), "id") : "?", why);
      continue;
    }
    packs.push_back(std::move(*pack));
  }
  return packs;
}

std::vector<Pack> MergePacks(const std::vector<Pack>& bundled, const std::vector<Pack>& newer,
                             const std::vector<Entry>& entries)
{
  std::vector<Pack> merged;
  for (const Pack& pack : bundled)
  {
    const auto it = std::ranges::find(newer, pack.id, &Pack::id);
    merged.push_back(it != newer.end() ? *it : pack);
  }
  for (const Pack& pack : newer)
  {
    if (std::ranges::find(merged, pack.id, &Pack::id) == merged.end())
      merged.push_back(pack);
  }
  std::vector<Pack> out;
  std::set<std::string> used;
  for (Pack& pack : merged)
  {
    // A pack and an entry share the list's ids.
    if (std::ranges::find(entries, pack.id, &Entry::id) != entries.end())
      continue;
    std::erase_if(pack.editions, [&](const PackEdition& e) {
      if (e.disc)
        return false;
      const auto entry = std::ranges::find(entries, e.entry, &Entry::id);
      return entry == entries.end() || entry->kind != "riivolution" || used.contains(e.entry);
    });
    const bool any_entry = std::ranges::any_of(pack.editions, [](const PackEdition& e) { return !e.disc; });
    if (!any_entry || (pack.feed && pack.editions.size() != 1))
      continue;
    for (const PackEdition& e : pack.editions)
      used.insert(e.entry);
    out.push_back(std::move(pack));
  }
  return out;
}

std::vector<long> VersionKey(std::string_view text)
{
  std::vector<long> out;
  for (const std::string& part : SplitString(std::string(text), '.'))
  {
    const bool digits = !part.empty() && std::ranges::all_of(part, [](unsigned char c) { return std::isdigit(c); });
    out.push_back(digits ? std::strtol(part.c_str(), nullptr, 10) : 0);
  }
  if (out.empty())
    out.push_back(0);
  return out;
}

bool IsVersion(std::string_view s)
{
  if (s.empty() || s.find('.') == std::string_view::npos || s.front() == '.' || s.back() == '.')
    return false;
  char prev = 0;
  for (const char c : s)
  {
    if ((c == '.' && prev == '.') || (c != '.' && !std::isdigit(static_cast<unsigned char>(c))))
      return false;
    prev = c;
  }
  return true;
}

std::string RrFeed::Latest() const
{
  return versions.empty() ? std::string() : versions.back().first;
}

std::optional<RrFeed> ParseRrFeed(std::string_view install, std::string_view versions,
                                  std::string_view deletions)
{
  RrFeed feed;
  const auto install_lines = Lines(Strip(install));
  if (!install_lines.empty())
    feed.install = ReplaceAll(Strip(install_lines[0]), RR_OLD_HOST, RR_NEW_HOST);
  for (const std::string& line : Lines(versions))
  {
    // "<version> <url> <name> <folder>"
    std::vector<std::string> parts;
    std::string rest = Strip(line);
    for (int i = 0; i < 3; ++i)
    {
      const size_t sp = rest.find(' ');
      if (sp == std::string::npos)
        break;
      parts.push_back(rest.substr(0, sp));
      rest = Strip(rest.substr(sp + 1));
    }
    parts.push_back(rest);
    if (parts.size() == 4 && IsVersion(parts[0]))
      feed.versions.emplace_back(parts[0], ReplaceAll(parts[1], RR_OLD_HOST, RR_NEW_HOST));
  }
  std::ranges::stable_sort(feed.versions, [](const auto& a, const auto& b) {
    return VersionKey(a.first) < VersionKey(b.first);
  });
  for (const std::string& line : Lines(deletions))
  {
    const std::string s = Strip(line);
    const size_t sp = s.find(' ');
    if (sp == std::string::npos)
      continue;
    const std::string v = s.substr(0, sp);
    if (IsVersion(v))
      feed.deletions.emplace_back(v, Strip(s.substr(sp + 1)));
  }
  // The address is checked where it is downloaded.
  if (feed.install.empty())
    return std::nullopt;
  return feed;
}

std::string RrLatest(std::string_view versions)
{
  const auto feed = ParseRrFeed("-", versions, "");
  return feed ? feed->Latest() : "";
}

std::vector<RrStep> PlanRrUpdate(const RrFeed& feed, std::string_view have)
{
  std::vector<RrStep> steps;
  auto done = VersionKey(have);
  for (const auto& [version, url] : feed.versions)
  {
    const auto key = VersionKey(version);
    if (key <= done)
      continue;
    RrStep step{version, url, {}};
    for (const auto& [dv, path] : feed.deletions)
    {
      const auto dkey = VersionKey(dv);
      if (done < dkey && dkey <= key)
      {
        // "/RetroRewind6/Tracks/120.szs"; the update zips themselves ("/6.13.5.zip") are not ours.
        std::string_view p = path;
        while (p.starts_with('/'))
          p.remove_prefix(1);
        const auto rel = SafeRelativePath(p);
        if (rel && rel->starts_with(std::string(RR_ROOT) + "/"))
          step.deletions.push_back(*rel);
      }
    }
    done = key;
    steps.push_back(std::move(step));
  }
  return steps;
}

std::string ReadRrVersion(const std::string& dir)
{
  std::string text;
  if (!File::ReadFileToString(dir + "/" + std::string(RR_ROOT) + "/version.txt", text))
    return {};
  text = Strip(text);
  return IsVersion(text) ? text : "";
}

std::string ApplyRrStep(const std::string& dir, const std::string& unpacked, const RrStep& step)
{
  const std::string root(RR_ROOT);
  std::error_code ec;
  // Updates hold only RetroRewind6/; anything else in one is left out.
  if (fs::is_directory(fs::path(unpacked) / root, ec))
    MergeTree((fs::path(unpacked) / root).string(), (fs::path(dir) / root).string());
  for (const std::string& rel : step.deletions)
  {
    const fs::path target = fs::path(dir) / rel;
    const auto status = fs::symlink_status(target, ec);
    if (fs::is_directory(status))
      fs::remove_all(target, ec);
    else if (fs::exists(status))
      fs::remove(target, ec);
  }
  // The boot reads riivolution/RetroRewind6.xml; updates bring only RetroRewind6/xml's.
  const fs::path xml = fs::path(dir) / root / "xml" / (root + ".xml");
  const fs::path riivolution = fs::path(dir) / "riivolution" / (root + ".xml");
  if (fs::is_regular_file(xml, ec) && fs::is_directory(riivolution.parent_path(), ec))
  {
    fs::copy_file(xml, riivolution, fs::copy_options::overwrite_existing, ec);
    if (ec)
      return "The update could not be put in place.";
  }
  const std::string version_file = (fs::path(dir) / root / "version.txt").string();
  if (!File::WriteStringToFile(version_file + ".new", step.version + "\n") ||
      !File::Rename(version_file + ".new", version_file))
  {
    return "The update could not be put in place.";
  }
  return {};
}

std::string PackRecordPath(const std::string& pack_id)
{
  return File::GetUserPath(D_USER_IDX) + "GameMods/Packs/" + pack_id + ".json";
}

PackRecord LoadPackRecord(const std::string& pack_id)
{
  PackRecord record;
  picojson::value root;
  std::string error;
  if (!IdOk(pack_id) || !JsonFromFile(PackRecordPath(pack_id), &root, &error) ||
      !root.is<picojson::object>())
  {
    return record;
  }
  const auto& o = root.get<picojson::object>();
  record.edition = Str(o, "edition");
  if (const auto it = o.find("installed"); it != o.end() && it->second.is<picojson::object>())
  {
    for (const auto& [id, v] : it->second.get<picojson::object>())
    {
      if (!IdOk(id) || !v.is<picojson::object>())
        continue;
      const auto& io = v.get<picojson::object>();
      record.installed[id] = {Str(io, "release"), ReadBoolFromJson(io, "file").value_or(false)};
    }
  }
  return record;
}

bool SavePackRecord(const std::string& pack_id, const PackRecord& record)
{
  if (!IdOk(pack_id))
    return false;
  picojson::object installed;
  for (const auto& [id, rec] : record.installed)
  {
    picojson::object io;
    io["release"] = picojson::value(rec.release);
    io["file"] = picojson::value(rec.file);
    installed[id] = picojson::value(std::move(io));
  }
  picojson::object root;
  root["edition"] = picojson::value(record.edition);
  root["installed"] = picojson::value(std::move(installed));
  const std::string path = PackRecordPath(pack_id);
  File::CreateFullPath(path);
  return JsonToFile(path, picojson::value(std::move(root)), true);
}

std::string EntryRelease(const Entry& entry)
{
  return entry.version.empty() ? entry.updated : entry.version;
}

const PackEdition& ChosenEdition(const Pack& pack, const PackRecord& record)
{
  if (const PackEdition* chosen = pack.Find(record.edition))
    return *chosen;
  for (const PackEdition& e : pack.editions)
  {
    std::error_code ec;
    if (!e.disc && fs::is_directory(RiivolutionDir(e.entry), ec))
      return e;
  }
  return pack.editions.front();
}

bool IsPackArchiveName(std::string_view name)
{
  std::string lower(name);
  Common::ToLower(&lower);
  if (lower.ends_with(".zip"))
    return true;
#if defined(HAVE_LIBARCHIVE) || (!defined(_WIN32) && !defined(ANDROID))
  // ExtractArchive's (Install.cpp).
  return lower.ends_with(".7z") || lower.ends_with(".rar");
#else
  return false;
#endif
}

std::string GetFeedLatest()
{
  std::lock_guard lock{s_feed_mutex};
  return s_feed_latest;
}

void SetFeedLatest(std::string version)
{
  std::lock_guard lock{s_feed_mutex};
  s_feed_latest = std::move(version);
}

// --- The list and its actions -----------------------------------------------------------------

namespace
{
const Entry* FindEntryIn(const std::vector<Entry>& entries, std::string_view id)
{
  const auto it = std::ranges::find(entries, id, &Entry::id);
  return it == entries.end() ? nullptr : &*it;
}

bool ForGame(const Entry& e, const std::string& game_id, std::optional<u16> revision)
{
  return std::ranges::find(e.game_ids, game_id) != e.game_ids.end() &&
         (!revision || e.revisions.empty() ||
          std::ranges::find(e.revisions, *revision) != e.revisions.end());
}

bool PackForGame(const Pack& pack, const std::vector<Entry>& entries, const std::string& game_id,
                 std::optional<u16> revision)
{
  return std::ranges::any_of(pack.editions, [&](const PackEdition& e) {
    const Entry* entry = e.disc ? nullptr : FindEntryIn(entries, e.entry);
    return entry && ForGame(*entry, game_id, revision);
  });
}

bool Installed(const PackEdition& e)
{
  std::error_code ec;
  return !e.disc && fs::is_directory(RiivolutionDir(e.entry), ec);
}

// What the worker installs for an edition: its entry, from Retro Rewind's server for a feed pack.
Entry InstallEntry(const Pack& pack, const Entry& entry)
{
  Entry e = entry;
  if (pack.feed)
  {
    Source feed;
    feed.type = "retro_rewind_feed";
    e.parts = {feed};
  }
  // The progress is the pack's.
  e.name = pack.name;
  return e;
}

std::vector<std::string> Siblings(const Pack& pack, const std::string& entry)
{
  std::vector<std::string> out;
  for (const PackEdition& e : pack.editions)
  {
    if (!e.disc && e.entry != entry)
      out.push_back(e.entry);
  }
  return out;
}

struct Chosen
{
  const PackEdition* edition = nullptr;
  const Entry* entry = nullptr;  // null for a disc image
};

Chosen Choose(const Pack& pack, const std::vector<Entry>& entries)
{
  Chosen c;
  c.edition = &ChosenEdition(pack, LoadPackRecord(pack.id));
  if (!c.edition->disc)
    c.entry = FindEntryIn(entries, c.edition->entry);
  return c;
}

// The installed version, and the newer one when there is one.
std::pair<std::string, std::string> Versions(const Pack& pack, const PackRecord& record,
                                             const PackEdition& edition, const Entry& entry)
{
  if (!Installed(edition))
    return {};
  if (pack.feed)
  {
    const std::string have = ReadRrVersion(RiivolutionDir(entry.id));
    const std::string latest = GetFeedLatest();
    const bool newer = !have.empty() && !latest.empty() && VersionKey(latest) > VersionKey(have);
    return {have, newer ? latest : ""};
  }
  const auto it = record.installed.find(edition.id);
  if (it == record.installed.end() || it->second.file || it->second.release.empty())
    return {};
  const std::string release = EntryRelease(entry);
  return {it->second.release, !release.empty() && release != it->second.release ? release : ""};
}
}  // namespace

const Pack* FindPack(const std::vector<Pack>& packs, std::string_view id)
{
  const auto it = std::ranges::find(packs, id, &Pack::id);
  return it == packs.end() ? nullptr : &*it;
}

bool PackInUse(const Pack& pack, const std::vector<Entry>& entries)
{
  const std::string running = RunningGameId();
  return !running.empty() && PackForGame(pack, entries, running, std::nullopt);
}

bool InPack(const std::vector<Pack>& packs, std::string_view entry_id)
{
  return std::ranges::any_of(packs, [&](const Pack& p) { return p.FindEntry(entry_id) != nullptr; });
}

std::vector<Item> PackItemsLocked(const std::vector<Pack>& packs, const std::vector<Entry>& entries,
                                  const std::string& game_id, u16 revision)
{
  std::vector<Item> items;
  for (const Pack& pack : packs)
  {
    if (!PackForGame(pack, entries, game_id, revision))
      continue;
    const PackRecord record = LoadPackRecord(pack.id);
    const PackEdition& chosen = ChosenEdition(pack, record);
    // What the row says comes from the chosen edition's entry, or the first one's for a disc image.
    const Entry* about = chosen.disc ? nullptr : FindEntryIn(entries, chosen.entry);
    for (const PackEdition& e : pack.editions)
    {
      if (!about && !e.disc)
        about = FindEntryIn(entries, e.entry);
    }
    if (!about)
      continue;

    Item item;
    item.id = pack.id;
    item.name = pack.name;
    item.author = about->author;
    item.notes = about->notes;
    item.homepage = about->homepage;
    item.category = about->category;
    item.version = about->version;
    item.updated = about->updated;
    item.verified = about->verified;
    item.recommended = about->recommended;
    item.link = pack.link;
    item.link_label = pack.link_label;
    for (size_t i = 0; i < pack.editions.size(); ++i)
    {
      const PackEdition& pe = pack.editions[i];
      const Entry* entry = pe.disc ? nullptr : FindEntryIn(entries, pe.entry);
      Edition e;
      e.id = pe.id;
      e.name = pe.name;
      e.tooltip = pe.tooltip;
      e.disc = pe.disc;
      e.size = entry ? entry->size : pe.size;
      e.downloads = entry && (pack.feed || !entry->LinkOnly());
      e.installed = Installed(pe);
      if (&pe == &chosen)
        item.edition = static_cast<int>(i);
      item.editions.push_back(std::move(e));
    }
    const Edition& shown = item.editions[static_cast<size_t>(item.edition)];
    item.size = shown.size;
    item.downloads = shown.downloads;
    // Retro Rewind comes from its own server; Deluxe X's packs can come from the player's zip.
    item.add_file = !chosen.disc && !pack.feed;
    if (chosen.disc)
    {
      item.state = State::Available;
      item.notes = chosen.tooltip;
    }
    else if (shown.installed)
      item.state = RiivolutionOnLocked(game_id, chosen.entry) ? State::On : State::Off;
    else
      item.state = shown.downloads ? State::Available : State::LinkOnly;
    if (!chosen.disc)
    {
      std::tie(item.installed_version, item.update_version) = Versions(pack, record, chosen, *about);
      item.update = !item.update_version.empty();
    }
    item.in_use = PackInUse(pack, entries);
    items.push_back(std::move(item));
  }
  return items;
}

Result SetEditionEnabledLocked(const Entry& entry, const std::vector<std::string>& siblings,
                               const std::string& game_id, bool enabled)
{
  if (enabled)
  {
    // Two editions' XMLs would both patch the game.
    for (const std::string& other : siblings)
    {
      if (!RiivolutionOnLocked(game_id, other))
        continue;
      Entry off;
      off.id = other;
      off.kind = "riivolution";
      if (const Result r = SetEnabledLocked(List::Mods, game_id, off, false); !r.ok)
        return r;
    }
  }
  return SetEnabledLocked(List::Mods, game_id, entry, enabled);
}

Result SetPackEnabledLocked(const Pack& pack, const std::vector<Entry>& entries,
                            const std::string& game_id, bool enabled)
{
  const Chosen c = Choose(pack, entries);
  if (enabled)
  {
    if (!c.entry || !Installed(*c.edition))
      return {false, "This edition is not installed."};
    return SetEditionEnabledLocked(*c.entry, Siblings(pack, c.entry->id), game_id, true);
  }
  for (const PackEdition& e : pack.editions)
  {
    if (e.disc || !RiivolutionOnLocked(game_id, e.entry))
      continue;
    Entry off;
    off.id = e.entry;
    off.kind = "riivolution";
    if (const Result r = SetEnabledLocked(List::Mods, game_id, off, false); !r.ok)
      return r;
  }
  return {true, {}};
}

Result RemovePackLocked(const Pack& pack, const std::vector<Entry>& entries,
                        const std::string& game_id)
{
  const Chosen c = Choose(pack, entries);
  if (!c.entry)
    return {false, "This edition is not installed."};
  if (Installed(*c.edition) && PackInUse(pack, entries))
    return {false, PACK_IN_USE};
  if (const Result r = SetEnabledLocked(List::Mods, game_id, *c.entry, false); !r.ok)
    return r;
  std::error_code ec;
  fs::remove_all(RiivolutionDir(c.entry->id), ec);
  if (ec)
    return {false, "The files could not be removed."};
  PackRecord record = LoadPackRecord(pack.id);
  if (record.installed.erase(c.edition->id) != 0)
    SavePackRecord(pack.id, record);
  return {true, {}};
}

bool StartPackInstall(const Pack& pack, const std::vector<Entry>& entries,
                      const std::string& game_id)
{
  const Chosen c = Choose(pack, entries);
  if (!c.entry || (!pack.feed && c.entry->LinkOnly()))
    return false;
  Job job;
  job.kind = Job::Kind::Install;
  if (Installed(*c.edition))
  {
    // Not under the running game's feet; the check for a newer version still runs.
    if (PackInUse(pack, entries))
      return false;
    const auto [have, newer] = Versions(pack, LoadPackRecord(pack.id), *c.edition, *c.entry);
    if (newer.empty())
      return false;
    job.kind = Job::Kind::Update;
  }
  job.entry = InstallEntry(pack, *c.entry);
  job.game_id = game_id;
  job.pack_id = pack.id;
  job.edition_id = c.edition->id;
  job.siblings = Siblings(pack, c.entry->id);
  return StartWorker(job);
}

bool StartPackFile(const Pack& pack, const std::vector<Entry>& entries, const std::string& game_id,
                   const std::string& path)
{
  const Chosen c = Choose(pack, entries);
  std::error_code ec;
  if (!c.entry || !IsPackArchiveName(PathToString(StringToPath(path).filename())) ||
      !fs::is_regular_file(StringToPath(path), ec) || (Installed(*c.edition) && PackInUse(pack, entries)))
  {
    return false;
  }
  Job job;
  job.kind = Job::Kind::AddFile;
  job.entry = InstallEntry(pack, *c.entry);
  job.game_id = game_id;
  job.pack_id = pack.id;
  job.edition_id = c.edition->id;
  job.siblings = Siblings(pack, c.entry->id);
  job.file = path;
  return StartWorker(job);
}

Result SetPackEdition(const Pack& pack, const std::string& edition_id)
{
  if (!pack.Find(edition_id))
    return {false, "That edition is not in the list."};
  PackRecord record = LoadPackRecord(pack.id);
  if (record.edition == edition_id)
    return {true, {}};
  record.edition = edition_id;
  if (!SavePackRecord(pack.id, record))
    return {false, "The choice could not be saved."};
  return {true, {}};
}

void RecordPackInstall(const Job& job)
{
  if (job.pack_id.empty())
    return;
  PackRecord record = LoadPackRecord(job.pack_id);
  PackRecord::Installed& rec = record.installed[job.edition_id];
  rec.file = job.kind == Job::Kind::AddFile;
  // A pack from the player's own file has no release: no Update is offered for it, as KartFrame.
  // Retro Rewind's version is its version.txt.
  rec.release = rec.file ? "" : EntryRelease(job.entry);
  if (record.edition.empty())
    record.edition = job.edition_id;
  SavePackRecord(job.pack_id, record);
}
}  // namespace GameMods::Internal
