// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 Boto VR contributors

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "Common.h"

namespace OnlineLibrary::SteamGridDB {

struct Game {
  int64_t id = 0;
  std::string name;
};

struct Grid {
  int64_t id = 0;
  std::string url;                       // https, on a steamgriddb.com host
  std::string style;                     // e.g. "alternate", "no_logo"
  int64_t width = 0;
  int64_t height = 0;
  std::string mime;                      // image/png or image/jpeg
};

// Lower-cases ASCII, drops bracketed tags such as "(USA)" or "[!]", moves a trailing ", The"
// to the front, turns "&" into "and", treats punctuation as spaces and drops a leading article.
// Non-ASCII bytes are kept, so "Pokémon" and "Pokemon" do not match: that is deliberate.
std::string NormalizeTitle(const std::string& title);

// Picks one grid style. Lower rank is preferred. Returns -1 for a style this client does not use.
int StyleRank(const std::string& style);

class Client {
 public:
  // The key is only checked for shape here; CheckKey() asks the server.
  static Result<Client> Create(const std::string& api_key, HttpFn http);

  // GET /api/v2/search/autocomplete/portal. Fails with Unauthorized for a bad key.
  Status CheckKey();

  // Returns the one game whose normalised name equals the title. Returns nothing (not an
  // error) when there is no match or the match is ambiguous: a wrong cover is worse than none.
  Result<std::optional<Game>> FindGame(const std::string& title);

  // 600x900 static grids with nsfw=false and humor=false, checked again on our side.
  Result<std::vector<Grid>> ListGrids(int64_t game_id);

  // The best grid by StyleRank, first in the server's order among equals. Nothing when none qualify.
  Result<std::optional<Grid>> BestGrid(int64_t game_id);

  // Fetches the picture bytes for a grid. Refuses anything over max_bytes (default 8 MiB),
  // anything that is not a PNG or JPEG, and any host that is not steamgriddb.com.
  // The key is never sent here.
  Result<std::string> DownloadPicture(const Grid& grid, uint64_t max_bytes = 8ull * 1024 * 1024);

 private:
  Client(std::string api_key, HttpFn http);

  std::string api_key_;
  HttpFn http_;
};

}  // namespace OnlineLibrary::SteamGridDB
