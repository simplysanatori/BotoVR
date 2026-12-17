// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 Boto VR contributors

#include "SteamGridDB.h"

#include <algorithm>
#include <cctype>

#include "Json.h"

namespace OnlineLibrary::SteamGridDB {
namespace {

const char kApiBase[] = "https://www.steamgriddb.com/api/v2";
constexpr size_t kMaxListItems = 200;
constexpr size_t kMaxStringBytes = 1024;
constexpr size_t kMaxApiResponseBytes = 4 * 1024 * 1024;

Error BadBody() {
  return {ErrorCode::BadResponse, 0, "The SteamGridDB answer was not in a shape this client understands."};
}

Error StatusError(int status) {
  switch (status) {
    case 401:
      return {ErrorCode::Unauthorized, status, "SteamGridDB did not accept the key."};
    case 403:
      return {ErrorCode::Forbidden, status, "SteamGridDB refused the request."};
    case 404:
      return {ErrorCode::NotFound, status, "SteamGridDB does not have that item."};
    case 429:
      return {ErrorCode::RateLimited, status, "SteamGridDB is rate limiting. Wait a while."};
    default:
      return {ErrorCode::BadResponse, status, "Unexpected answer from SteamGridDB (HTTP " + std::to_string(status) + ")."};
  }
}

// Sends one request. SteamGridDB redirects are not followed: a redirect is an error, so the key
// is never sent to any other address.
Result<HttpResponse> Send(const HttpFn& http, const std::string& bearer, HttpRequest request) {
  if (!http) {
    return Error{ErrorCode::InvalidInput, 0, "No HTTP function was given to the client."};
  }
  if (!bearer.empty()) {
    request.headers.push_back({"Authorization", "Bearer " + bearer});
  }
  request.headers.push_back({"Accept", "application/json"});
  HttpResponse response = http(request);
  if (response.failure == TransportFailure::NoConnection || response.failure == TransportFailure::Other) {
    return Error{ErrorCode::NoConnection, 0, "SteamGridDB could not be reached."};
  }
  if (response.failure == TransportFailure::Cancelled) {
    return Error{ErrorCode::Cancelled, 0, "The download was cancelled."};
  }
  if (response.failure == TransportFailure::DiskError) {
    return Error{ErrorCode::DiskError, 0, "The file could not be written."};
  }
  if (response.failure == TransportFailure::TooLarge) {
    return Error{ErrorCode::TooLarge, 0, "SteamGridDB sent more data than was allowed."};
  }
  if (response.status >= 300 && response.status < 400) {
    return Error{ErrorCode::Redirect, response.status, "SteamGridDB redirected, which this client does not follow."};
  }
  return response;
}

bool IsArticle(const std::string& word) {
  return word == "the" || word == "a" || word == "an";
}

// True for https URLs whose host is steamgriddb.com or one of its subdomains.
bool IsSteamGridDbHost(const std::string& url) {
  const std::string prefix = "https://";
  if (url.size() <= prefix.size() || url.compare(0, prefix.size(), prefix) != 0) {
    return false;
  }
  const size_t end = url.find_first_of(":/?#", prefix.size());
  const std::string host = url.substr(prefix.size(), end == std::string::npos ? std::string::npos : end - prefix.size());
  if (host == "steamgriddb.com") {
    return true;
  }
  const std::string suffix = ".steamgriddb.com";
  return host.size() > suffix.size() && host.compare(host.size() - suffix.size(), suffix.size(), suffix) == 0;
}

Result<std::vector<Game>> ParseGames(const JsonNode& root) {
  std::vector<JsonNode> items;
  if (!root.Member("data").Items(kMaxListItems, &items)) {
    return BadBody();
  }
  std::vector<Game> games;
  for (const JsonNode& item : items) {
    Game game;
    if (!item.GetInt("id", &game.id) || !item.GetString("name", &game.name) || game.name.size() > kMaxStringBytes) {
      return BadBody();
    }
    games.push_back(game);
  }
  return games;
}

}  // namespace

std::string NormalizeTitle(const std::string& title) {
  // Drop tags in round or square brackets: region, revision and dump flags.
  std::string text;
  int round = 0;
  int square = 0;
  for (const char c : title) {
    if (c == '(') {
      ++round;
    } else if (c == '[') {
      ++square;
    } else if (c == ')' && round > 0) {
      --round;
    } else if (c == ']' && square > 0) {
      --square;
    } else if (round == 0 && square == 0) {
      text += c;
    }
  }

  // "Legend, The" -> "The Legend".
  std::string trimmed = text;
  while (!trimmed.empty() && std::isspace(static_cast<unsigned char>(trimmed.back()))) {
    trimmed.pop_back();
  }
  for (const char* suffix : {", the", ", a", ", an"}) {
    const std::string tail = suffix;
    if (trimmed.size() > tail.size()) {
      std::string lower_tail;
      for (size_t i = trimmed.size() - tail.size(); i < trimmed.size(); ++i) {
        lower_tail += static_cast<char>(std::tolower(static_cast<unsigned char>(trimmed[i])));
      }
      if (lower_tail == tail) {
        trimmed = std::string(suffix + 2) + " " + trimmed.substr(0, trimmed.size() - tail.size());
        break;
      }
    }
  }

  std::vector<std::string> words;
  std::string word;
  const auto flush = [&] {
    if (!word.empty()) {
      words.push_back(word);
      word.clear();
    }
  };
  for (size_t i = 0; i < trimmed.size(); ++i) {
    const unsigned char c = static_cast<unsigned char>(trimmed[i]);
    if (c == '&') {
      flush();
      words.push_back("and");
    } else if (c >= 0x80) {
      word += static_cast<char>(c);  // kept as-is: accented names must match exactly
    } else if (std::isalnum(c)) {
      word += static_cast<char>(std::tolower(c));
    } else {
      flush();
    }
  }
  flush();

  if (!words.empty() && IsArticle(words.front())) {
    words.erase(words.begin());
  }
  std::string out;
  for (const std::string& w : words) {
    out += (out.empty() ? "" : " ") + w;
  }
  return out;
}

int StyleRank(const std::string& style) {
  // Clean, store-like art first. Blurred backgrounds come last.
  static const char* const kOrder[] = {"alternate", "no_logo", "white_logo", "materials", "blurred"};
  for (size_t i = 0; i < sizeof(kOrder) / sizeof(kOrder[0]); ++i) {
    if (style == kOrder[i]) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

Result<Client> Client::Create(const std::string& api_key, HttpFn http) {
  try {
    if (api_key.size() < 16 || api_key.size() > 256) {
      return Error{ErrorCode::InvalidInput, 0, "The SteamGridDB key has the wrong length."};
    }
    for (const unsigned char c : api_key) {
      if (c <= 0x20 || c >= 0x7f) {
        return Error{ErrorCode::InvalidInput, 0, "The SteamGridDB key has spaces or unusual characters."};
      }
    }
    return Client(api_key, std::move(http));
  } catch (...) {
    return Error{ErrorCode::BadResponse, 0, "The request could not be completed."};
  }
}

Client::Client(std::string api_key, HttpFn http) : api_key_(std::move(api_key)), http_(std::move(http)) {}

Status Client::CheckKey() {
  try {
    HttpRequest request;
    request.url = std::string(kApiBase) + "/search/autocomplete/portal";
    request.max_bytes = kMaxApiResponseBytes;
    auto response = Send(http_, api_key_, request);
    if (!response) {
      return response.error();
    }
    if (response.value().status != 200) {
      return StatusError(response.value().status);
    }
    auto root = JsonNode::Parse(response.value().body);
    if (!root) {
      return root.error();
    }
    bool success = false;
    if (!root.value().GetBool("success", &success) || !success) {
      return BadBody();
    }
    return Unit{};
  } catch (...) {
    return Error{ErrorCode::BadResponse, 0, "The request could not be completed."};
  }
}

Result<std::optional<Game>> Client::FindGame(const std::string& title) {
  try {
    const std::string wanted = NormalizeTitle(title);
    if (wanted.empty()) {
      return std::optional<Game>{};
    }
    HttpRequest request;
    request.url = std::string(kApiBase) + "/search/autocomplete/" + PercentEncode(title);
    request.max_bytes = kMaxApiResponseBytes;
    auto response = Send(http_, api_key_, request);
    if (!response) {
      return response.error();
    }
    if (response.value().status != 200) {
      return StatusError(response.value().status);
    }
    auto root = JsonNode::Parse(response.value().body);
    if (!root) {
      return root.error();
    }
    auto games = ParseGames(root.value());
    if (!games) {
      return games.error();
    }

    std::vector<Game> exact;
    for (const Game& game : games.value()) {
      if (NormalizeTitle(game.name) == wanted) {
        exact.push_back(game);
      }
    }
    if (exact.size() == 1) {
      return std::optional<Game>(exact.front());
    }
    // Two different games with the same name: refuse to guess.
    return std::optional<Game>{};
  } catch (...) {
    return Error{ErrorCode::BadResponse, 0, "The request could not be completed."};
  }
}

Result<std::vector<Grid>> Client::ListGrids(int64_t game_id) {
  try {
    if (game_id <= 0) {
      return Error{ErrorCode::InvalidInput, 0, "The game ID is not valid."};
    }
    HttpRequest request;
    request.url = std::string(kApiBase) + "/grids/game/" + std::to_string(game_id) +
                  "?dimensions=600x900&types=static&nsfw=false&humor=false";
    request.max_bytes = kMaxApiResponseBytes;
    auto response = Send(http_, api_key_, request);
    if (!response) {
      return response.error();
    }
    if (response.value().status != 200) {
      return StatusError(response.value().status);
    }
    auto root = JsonNode::Parse(response.value().body);
    if (!root) {
      return root.error();
    }
    std::vector<JsonNode> items;
    if (!root.value().Member("data").Items(kMaxListItems, &items)) {
      return BadBody();
    }
    std::vector<Grid> grids;
    for (const JsonNode& item : items) {
      Grid grid;
      std::string style;
      bool nsfw = true;
      bool humor = true;
      if (!item.GetInt("id", &grid.id) || !item.GetString("url", &grid.url) || !item.GetString("mime", &grid.mime) ||
          !item.GetInt("width", &grid.width) || !item.GetInt("height", &grid.height) || !item.GetBool("nsfw", &nsfw) ||
          !item.GetBool("humor", &humor)) {
        return BadBody();
      }
      if (item.HasMember("style") && !item.Member("style").IsNull() && !item.GetString("style", &style)) {
        return BadBody();
      }
      grid.style = style;
      const bool image = grid.mime == "image/png" || grid.mime == "image/jpeg";
      if (nsfw || humor || !image || grid.url.size() > kMaxStringBytes || !IsSteamGridDbHost(grid.url)) {
        continue;
      }
      grids.push_back(grid);
    }
    return grids;
  } catch (...) {
    return Error{ErrorCode::BadResponse, 0, "The request could not be completed."};
  }
}

Result<std::optional<Grid>> Client::BestGrid(int64_t game_id) {
  try {
    auto grids = ListGrids(game_id);
    if (!grids) {
      return grids.error();
    }
    std::optional<Grid> best;
    int best_rank = -1;
    for (const Grid& grid : grids.value()) {
      const int rank = StyleRank(grid.style);
      const bool image = grid.mime == "image/png" || grid.mime == "image/jpeg";
      if (rank < 0 || !image || grid.width != 600 || grid.height != 900) {
        continue;
      }
      if (!best || rank < best_rank) {
        best = grid;
        best_rank = rank;
      }
    }
    return best;
  } catch (...) {
    return Error{ErrorCode::BadResponse, 0, "The request could not be completed."};
  }
}

Result<std::string> Client::DownloadPicture(const Grid& grid, uint64_t max_bytes) {
  try {
    if (!IsSteamGridDbHost(grid.url)) {
      return Error{ErrorCode::BadResponse, 0, "The picture is not on a SteamGridDB address."};
    }
    HttpRequest request;
    request.url = grid.url;  // no key: the picture host does not need it
    request.max_bytes = max_bytes > 0 ? max_bytes : 8ull * 1024 * 1024;
    auto response = Send(http_, "", request);
    if (!response) {
      return response.error();
    }
    if (response.value().status != 200) {
      return StatusError(response.value().status);
    }
    const std::string& body = response.value().body;
    const bool png = body.size() > 8 && body.compare(0, 8, std::string("\x89PNG\r\n\x1a\n", 8)) == 0;
    const bool jpeg = body.size() > 3 && static_cast<unsigned char>(body[0]) == 0xff &&
                      static_cast<unsigned char>(body[1]) == 0xd8 && static_cast<unsigned char>(body[2]) == 0xff;
    if (!png && !jpeg) {
      return Error{ErrorCode::BadResponse, 0, "The picture is not a PNG or JPEG."};
    }
    return body;
  } catch (...) {
    return Error{ErrorCode::BadResponse, 0, "The request could not be completed."};
  }
}

}  // namespace OnlineLibrary::SteamGridDB
