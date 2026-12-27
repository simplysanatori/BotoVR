// Copyright 2026 Boto VR contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/WiiU/WiiUPacks.h"

#include <algorithm>
#include <array>

#include <fmt/format.h>

#include "Common/CommonPaths.h"
#include "Common/FileUtil.h"
#include "Common/StringUtil.h"
#include "Core/WiiU/WiiUGame.h"
#include "Core/WiiU/WiiULibrary.h"

namespace WiiU
{
namespace
{
// Each call has the folders: the first of any may be the one that starts Cemu's settings.
template <typename F>
auto WithFolders(F function)
{
  const Folders folders = GetFolders();
  File::CreateFullPath(folders.user + DIR_SEP);
  File::CreateFullPath(folders.cache + DIR_SEP);
  const BotoWiiUFolders named{folders.data.c_str(), folders.user.c_str(), folders.cache.c_str()};
  return function(&named);
}

// "Mario Kart 8/Graphics/Resolution" is in the second part's group. What helps most is first.
int GetOrder(std::string_view path)
{
  static constexpr std::array<std::string_view, 4> GROUPS{"Graphics", "Enhancements",
                                                          "Workarounds", "Mods"};
  const size_t slash = path.find('/');
  const std::string_view rest = slash == path.npos ? std::string_view{} : path.substr(slash + 1);
  return static_cast<int>(std::ranges::find(GROUPS, rest.substr(0, rest.find('/'))) -
                          GROUPS.begin());
}

struct Found
{
  std::string path;
  GameMods::Item item;
};

void AddPack(void* user, const BotoWiiUPack* pack)
{
  GameMods::Item item;
  item.id = pack->id;
  // Cemu's list goes by the path, too: a pack's own name may be the game's.
  const std::string path = pack->path;
  item.name = path.substr(path.rfind('/') + 1);
  if (item.name.empty())
    item.name = pack->name;
  item.notes = pack->description;
  std::ranges::replace(item.notes, '\n', ' ');
  item.state = pack->on ? GameMods::State::On : GameMods::State::Off;
  for (int i = 0; i < pack->choice_count; ++i)
  {
    const BotoWiiUPackChoice& from = pack->choices[i];
    GameMods::Choice& choice = item.choices.emplace_back();
    choice.name = from.name;
    choice.options.assign(from.options, from.options + from.option_count);
    choice.chosen = from.chosen;
  }
  static_cast<std::vector<Found>*>(user)->push_back({path, std::move(item)});
}

GameMods::Result Set(u64 title_id, const std::string& id, bool enabled, const char* choice,
                     const char* option)
{
  std::string error;
  const Library* const library = GetLibrary(&error);
  if (!library)
    return {false, error};
  const bool done = WithFolders([&](const BotoWiiUFolders* folders) {
    return library->set_pack(folders, title_id, id.c_str(), enabled, choice, option) != 0;
  });
  return done ? GameMods::Result{true, {}} :
                GameMods::Result{false, "That item is not in the list for this game."};
}
}  // namespace

std::string GetModsID(u64 title_id)
{
  return fmt::format("{:016x}", title_id);
}

std::optional<u64> ParseModsID(std::string_view id)
{
  u64 title_id = 0;
  // Every title's ID begins so.
  if (id.size() != 16 || !id.starts_with("0005") ||
      !TryParse(std::string(id), &title_id, 16))
  {
    return std::nullopt;
  }
  return title_id;
}

std::string GetGraphicPacksDir()
{
  return GetFolders().user + "/graphicPacks";
}

std::string GetDownloadedPacksDir()
{
  return GetGraphicPacksDir() + "/downloadedGraphicPacks";
}

std::vector<GameMods::Item> GetGraphicPacks(u64 title_id)
{
  std::vector<GameMods::Item> items;
  std::string error;
  const Library* const library = GetLibrary(&error);
  if (!library || !File::IsDirectory(GetGraphicPacksDir()))
    return items;
  std::vector<Found> found;
  WithFolders([&](const BotoWiiUFolders* folders) {
    library->packs(folders, title_id, &found, AddPack);
    return true;
  });
  std::ranges::stable_sort(found, {}, [](const Found& f) { return GetOrder(f.path); });
  for (Found& f : found)
    items.push_back(std::move(f.item));
  return items;
}

GameMods::Result SetGraphicPack(u64 title_id, const std::string& id, bool enabled)
{
  return Set(title_id, id, enabled, nullptr, nullptr);
}

GameMods::Result SetGraphicPackChoice(u64 title_id, const std::string& id,
                                      const std::string& choice, const std::string& option)
{
  return Set(title_id, id, true, choice.c_str(), option.c_str());
}
}  // namespace WiiU
