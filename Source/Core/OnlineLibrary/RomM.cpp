// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 Boto VR contributors

#include "RomM.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <sstream>

#include "Hash.h"
#include "Json.h"

namespace OnlineLibrary::RomM {
namespace {

// Limits on what the server may send. Anything above them is refused, not trimmed.
constexpr size_t kMaxJsonResponseBytes = 16 * 1024 * 1024;
constexpr uint64_t kMaxRomBytes = 64ull * 1024 * 1024 * 1024;
constexpr uint64_t kMaxSaveUploadBytes = 64ull * 1024 * 1024;
constexpr uint64_t kMaxSmallResponseBytes = 1024 * 1024;
constexpr size_t kMaxListItems = 10000;
constexpr size_t kMaxStringBytes = 1024;
constexpr size_t kMaxFilesPerRom = 1000;
constexpr int kMaxRedirects = 3;

const char* const kAllowedScopes[] = {"me.read", "roms.read", "platforms.read", "assets.read", "assets.write"};

bool IsPrintableNoSpace(const std::string& text) {
  for (const unsigned char c : text) {
    if (c <= 0x20 || c >= 0x7f) {
      return false;
    }
  }
  return true;
}

bool IsTokenLike(const std::string& text, size_t min_length, size_t max_length) {
  return text.size() >= min_length && text.size() <= max_length && IsPrintableNoSpace(text);
}

std::string JsonEscape(const std::string& text) {
  std::string out = "\"";
  for (const unsigned char c : text) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (c < 0x20) {
          char buffer[8];
          std::snprintf(buffer, sizeof(buffer), "\\u%04x", c);
          out += buffer;
        } else {
          out += static_cast<char>(c);
        }
    }
  }
  out += '"';
  return out;
}

Error HttpStatusError(int status) {
  switch (status) {
    case 401:
      return {ErrorCode::Unauthorized, status, "The server did not accept the sign-in. Sign in again."};
    case 403:
      return {ErrorCode::Forbidden, status, "The server refused this request. The token may lack the scope it needs."};
    case 404:
      return {ErrorCode::NotFound, status, "The server does not have that item."};
    case 409:
      return {ErrorCode::Conflict, status,
              "The server has a newer save for this slot, so nothing was uploaded."};
    case 413:
      return {ErrorCode::TooLarge, status, "The server refused the file because it is too large."};
    case 429:
      return {ErrorCode::RateLimited, status, "The server is busy. Wait a while before trying again."};
    default:
      break;
  }
  if (status >= 500) {
    return {ErrorCode::BadResponse, status, "The server had an internal error (HTTP " + std::to_string(status) + ")."};
  }
  return {ErrorCode::BadResponse, status, "Unexpected answer from the server (HTTP " + std::to_string(status) + ")."};
}

Error TransportError(TransportFailure failure) {
  switch (failure) {
    case TransportFailure::Cancelled:
      return {ErrorCode::Cancelled, 0, "The transfer was cancelled. The partial file is kept for a later resume."};
    case TransportFailure::DiskError:
      return {ErrorCode::DiskError, 0, "The file could not be written."};
    case TransportFailure::TooLarge:
      return {ErrorCode::TooLarge, 0, "The server sent more data than was allowed."};
    case TransportFailure::NoConnection:
    case TransportFailure::Other:
    case TransportFailure::None:
      break;
  }
  return {ErrorCode::NoConnection, 0, "The server could not be reached."};
}

// Bounded reads: a missing optional string is fine, a wrong type or an over-long one is not.
bool OptionalString(const JsonNode& node, const char* key, std::string* out, bool* bad) {
  out->clear();
  if (!node.HasMember(key) || node.Member(key).IsNull()) {
    return true;
  }
  if (!node.GetString(key, out) || out->size() > kMaxStringBytes) {
    *bad = true;
    return false;
  }
  return true;
}

Error BadBody() {
  return {ErrorCode::BadResponse, 0, "The server sent an answer in a shape this client does not understand."};
}

// Resolves a Location header against the URL that was asked for. Only absolute or root-relative values.
Result<std::string> ResolveLocation(const std::string& from, const std::string& location) {
  if (location.size() > 2048) {
    return BadBody();
  }
  if (location.rfind("https://", 0) == 0 || location.rfind("http://", 0) == 0) {
    return location;
  }
  if (!location.empty() && location[0] == '/' && (location.size() < 2 || location[1] != '/')) {
    return UrlOrigin(from) + location;
  }
  return BadBody();
}

// Sends a request and follows redirects only within the same origin. A redirect to another
// host is refused before anything is sent there, so the token never leaves the server.
Result<HttpResponse> SendChecked(const HttpFn& http, const ClientOptions& options, const std::string& token,
                                 HttpRequest request) {
  if (!http) {
    return Error{ErrorCode::InvalidInput, 0, "No HTTP function was given to the client."};
  }
  const std::string origin = UrlOrigin(request.url);
  for (int hop = 0; hop <= kMaxRedirects; ++hop) {
    HttpRequest attempt = request;
    if (FindHeader(attempt.headers, "Accept").empty()) {
      attempt.headers.push_back({"Accept", "application/json"});
    }
    if (!token.empty() && FindHeader(attempt.headers, "Authorization").empty()) {
      attempt.headers.push_back({"Authorization", "Bearer " + token});
    }
    HttpResponse response = http(attempt);
    if (response.failure != TransportFailure::None) {
      return TransportError(response.failure);
    }
    const bool redirect = response.status == 301 || response.status == 302 || response.status == 303 ||
                          response.status == 307 || response.status == 308;
    if (!redirect) {
      return response;
    }
    const auto next = ResolveLocation(request.url, FindHeader(response.headers, "Location"));
    if (!next) {
      return next.error();
    }
    if (UrlOrigin(next.value()) != origin) {
      return Error{ErrorCode::Redirect, response.status,
                   "The server redirected to another address. The request was not sent there."};
    }
    if (next.value().rfind("http://", 0) == 0 && !options.allow_plain_http) {
      return Error{ErrorCode::Insecure, response.status, "The redirect went to plain http, which is not allowed."};
    }
    request.url = next.value();
    if (response.status == 303 || ((response.status == 301 || response.status == 302) && request.method == Method::Post)) {
      request.method = Method::Get;
      request.body.clear();
    }
  }
  return Error{ErrorCode::BadResponse, 0, "The server redirected too many times."};
}

bool FileExists(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  return static_cast<bool>(in);
}

// Size of a file, or 0 when it does not exist or cannot be read.
uint64_t FileSizeOrZero(const std::string& path) {
  std::ifstream in(path, std::ios::binary | std::ios::ate);
  if (!in) {
    return 0;
  }
  const std::streamoff end = in.tellg();
  return end < 0 ? 0 : static_cast<uint64_t>(end);
}

void RemoveFile(const std::string& path) {
  std::remove(path.c_str());
}

// "Name.ext" -> "Name"; "Name" -> "Name".
std::string WithoutExtension(const std::string& name) {
  const size_t dot = name.rfind('.');
  if (dot == std::string::npos || dot == 0) {
    return name;
  }
  return name.substr(0, dot);
}

std::string JoinPath(const std::string& directory, const std::string& name) {
  std::string dir = directory;
  while (!dir.empty() && (dir.back() == '/' || dir.back() == '\\')) {
    dir.pop_back();
  }
  return dir + "/" + name;
}

// Strongest hash the server gave us, so a single-file ROM is checked when possible.
bool PickHash(const Rom& rom, HashKind* kind, std::string* value) {
  if (!rom.sha1.empty()) {
    *kind = HashKind::Sha1;
    *value = rom.sha1;
    return true;
  }
  if (!rom.md5.empty()) {
    *kind = HashKind::Md5;
    *value = rom.md5;
    return true;
  }
  if (!rom.crc32.empty()) {
    *kind = HashKind::Crc32;
    *value = rom.crc32;
    return true;
  }
  return false;
}

Result<std::vector<Platform>> ParsePlatforms(const JsonNode& root) {
  std::vector<JsonNode> items;
  if (!root.Items(kMaxListItems, &items)) {
    return BadBody();
  }
  std::vector<Platform> out;
  out.reserve(items.size());
  for (const JsonNode& item : items) {
    Platform platform;
    bool bad = false;
    if (!item.GetInt("id", &platform.id) || !item.GetString("slug", &platform.slug) ||
        !OptionalString(item, "fs_slug", &platform.fs_slug, &bad) || !OptionalString(item, "name", &platform.name, &bad) ||
        platform.slug.size() > kMaxStringBytes || bad) {
      return BadBody();
    }
    if (item.HasMember("rom_count") && !item.GetInt("rom_count", &platform.rom_count)) {
      return BadBody();
    }
    out.push_back(platform);
  }
  return out;
}

Result<Rom> ParseRom(const JsonNode& node, const std::string& origin) {
  Rom rom;
  bool bad = false;
  if (!node.GetInt("id", &rom.id) || !node.GetInt("platform_id", &rom.platform_id) ||
      !node.GetString("fs_name", &rom.fs_name) || rom.fs_name.size() > kMaxStringBytes) {
    return BadBody();
  }
  OptionalString(node, "name", &rom.name, &bad);
  if (bad) {
    return BadBody();
  }
  int64_t size = 0;
  if (node.HasMember("fs_size_bytes")) {
    if (!node.GetInt("fs_size_bytes", &size) || size < 0) {
      return BadBody();
    }
    rom.size_bytes = static_cast<uint64_t>(size);
  }

  struct HashField {
    const char* key;
    HashKind kind;
    std::string* out;
  };
  const HashField hashes[] = {{"sha1_hash", HashKind::Sha1, &rom.sha1},
                              {"md5_hash", HashKind::Md5, &rom.md5},
                              {"crc_hash", HashKind::Crc32, &rom.crc32}};
  for (const HashField& field : hashes) {
    std::string value;
    OptionalString(node, field.key, &value, &bad);
    if (bad) {
      return BadBody();
    }
    if (value.empty()) {
      continue;
    }
    if (!IsHexDigest(value, field.kind)) {
      return BadBody();  // a malformed hash is a server problem, not "no hash"
    }
    for (char& c : value) {
      if (c >= 'A' && c <= 'Z') {
        c = static_cast<char>(c - 'A' + 'a');
      }
    }
    *field.out = value;
  }

  // Covers: the RomM-hosted path needs the token; the external URL does not.
  std::string path_cover;
  std::string url_cover;
  OptionalString(node, "path_cover_large", &path_cover, &bad);
  OptionalString(node, "url_cover", &url_cover, &bad);
  if (bad) {
    return BadBody();
  }
  if (!path_cover.empty() && path_cover[0] == '/' && (path_cover.size() < 2 || path_cover[1] != '/')) {
    rom.cover_url = origin + path_cover;
  } else if (url_cover.rfind("https://", 0) == 0) {
    rom.cover_url = url_cover;
  }

  bool has_multiple = false;
  node.GetBool("has_multiple_files", &has_multiple);
  std::vector<JsonNode> files;
  if (node.HasMember("files") && !node.Member("files").IsNull()) {
    if (!node.Member("files").Items(kMaxFilesPerRom, &files)) {
      return BadBody();
    }
  }
  for (const JsonNode& file : files) {
    RomFile entry;
    int64_t file_size = 0;
    if (!file.GetInt("id", &entry.id) || !file.GetString("file_name", &entry.file_name) ||
        !file.GetInt("file_size_bytes", &file_size) || file_size < 0 || entry.file_name.size() > kMaxStringBytes) {
      return BadBody();
    }
    entry.size_bytes = static_cast<uint64_t>(file_size);
    rom.files.push_back(entry);
  }
  rom.multi_file = has_multiple || rom.files.size() > 1;
  return rom;
}

}  // namespace

Result<Client> Client::Create(const std::string& server_address, HttpFn http, const ClientOptions& options) {
  try {
    Result<std::string> base = NormalizeServerUrl(server_address, options);
    if (!base) {
      return base.error();
    }
    return Client(base.value(), std::move(http), options);
  } catch (...) {
    return Error{ErrorCode::BadResponse, 0, "The request could not be completed."};
  }
}

Client::Client(std::string base_url, HttpFn http, ClientOptions options)
    : base_url_(std::move(base_url)), http_(std::move(http)), options_(options) {}

Status Client::SetToken(const std::string& token) {
  try {
    if (!IsTokenLike(token, 8, 512)) {
      return Error{ErrorCode::InvalidInput, 0, "The token is empty or has spaces or unusual characters."};
    }
    token_ = token;
    return Unit{};
  } catch (...) {
    return Error{ErrorCode::BadResponse, 0, "The request could not be completed."};
  }
}

Status Client::CheckToken() {
  try {
    if (token_.empty()) {
      return Error{ErrorCode::Unauthorized, 0, "No token is set."};
    }
    HttpRequest request;
    request.url = base_url_ + "/api/platforms";
    auto response = SendChecked(http_, options_, token_, request);
    if (!response) {
      return response.error();
    }
    if (response.value().status != 200) {
      return HttpStatusError(response.value().status);
    }
    return Unit{};
  } catch (...) {
    return Error{ErrorCode::BadResponse, 0, "The request could not be completed."};
  }
}

Result<ServerInfo> Client::Heartbeat() {
  try {
    HttpRequest request;
    request.url = base_url_ + "/api/heartbeat";
    auto response = SendChecked(http_, options_, "", request);
    if (!response) {
      return response.error();
    }
    if (response.value().status != 200) {
      return HttpStatusError(response.value().status);
    }
    auto root = JsonNode::Parse(response.value().body);
    if (!root) {
      return root.error();
    }
    ServerInfo info;
    if (!root.value().Member("SYSTEM").GetString("VERSION", &info.version) || info.version.empty() || info.version.size() > 64) {
      return BadBody();
    }
    return info;
  } catch (...) {
    return Error{ErrorCode::BadResponse, 0, "The request could not be completed."};
  }
}

Result<DeviceAuthStart> Client::StartDeviceAuth(const DeviceInfo& device, const std::vector<std::string>& scopes) {
  try {
    if (device.client_device_identifier.empty() || device.client_device_identifier.size() > 255 ||
        device.name.empty() || device.name.size() > 255 || device.client.empty() || device.client.size() > 50 ||
        device.platform.size() > 50 || device.client_version.size() > 50) {
      return Error{ErrorCode::InvalidInput, 0, "The device name or identifier is empty or too long."};
    }
    if (scopes.empty() || scopes.size() > 5) {
      return Error{ErrorCode::InvalidInput, 0, "Ask for one to five scopes."};
    }
    std::string scope_list;
    for (const std::string& scope : scopes) {
      bool allowed = false;
      for (const char* known : kAllowedScopes) {
        allowed = allowed || scope == known;
      }
      if (!allowed) {
        return Error{ErrorCode::InvalidInput, 0, "That scope is not one this client asks for."};
      }
      scope_list += (scope_list.empty() ? "" : ",") + JsonEscape(scope);
    }

    std::string body = "{\"client_device_identifier\":" + JsonEscape(device.client_device_identifier) +
                       ",\"name\":" + JsonEscape(device.name) + ",\"client\":" + JsonEscape(device.client);
    if (!device.platform.empty()) {
      body += ",\"platform\":" + JsonEscape(device.platform);
    }
    if (!device.client_version.empty()) {
      body += ",\"client_version\":" + JsonEscape(device.client_version);
    }
    body += ",\"requested_scopes\":[" + scope_list + "]}";

    HttpRequest request;
    request.method = Method::Post;
    request.url = base_url_ + "/api/auth/device/init";
    request.headers.push_back({"Content-Type", "application/json"});
    request.body = body;
    request.max_bytes = kMaxSmallResponseBytes;
    auto response = SendChecked(http_, options_, "", request);
    if (!response) {
      return response.error();
    }
    if (response.value().status != 201 && response.value().status != 200) {
      return HttpStatusError(response.value().status);
    }
    auto root = JsonNode::Parse(response.value().body);
    if (!root) {
      return root.error();
    }

    DeviceAuthStart start;
    std::string path;
    int64_t expires = 0;
    int64_t interval = 0;
    if (!root.value().GetString("device_code", &start.device_code) ||
        !root.value().GetString("user_code", &start.user_code) ||
        !root.value().GetString("verification_path_complete", &path) || !root.value().GetInt("expires_in", &expires) ||
        !root.value().GetInt("interval", &interval)) {
      return BadBody();
    }
    // The path comes back relative; anything with a scheme or "//" is not ours to follow.
    if (start.device_code.empty() || start.device_code.size() > 128 || !IsPrintableNoSpace(start.device_code) ||
        start.user_code.empty() || start.user_code.size() > 32 || path.empty() || path.size() > 512 || path[0] != '/' ||
        (path.size() > 1 && path[1] == '/') || path.find("://") != std::string::npos ||
        expires < 1 || expires > 3600 || interval < 1 || interval > 60) {
      return BadBody();
    }
    start.expires_in = static_cast<uint32_t>(expires);
    start.interval = static_cast<uint32_t>(interval);
    start.verification_url = base_url_ + path;
    return start;
  } catch (...) {
    return Error{ErrorCode::BadResponse, 0, "The request could not be completed."};
  }
}

Result<DevicePoll> Client::PollDeviceAuth(const std::string& device_code, uint32_t interval) {
  try {
    if (device_code.empty() || device_code.size() > 128 || !IsPrintableNoSpace(device_code)) {
      return Error{ErrorCode::InvalidInput, 0, "The device code is not valid."};
    }
    HttpRequest request;
    request.method = Method::Post;
    request.url = base_url_ + "/api/auth/device/token";
    request.headers.push_back({"Content-Type", "application/json"});
    request.body = "{\"device_code\":" + JsonEscape(device_code) + "}";
    request.max_bytes = kMaxSmallResponseBytes;
    auto response = SendChecked(http_, options_, "", request);
    if (!response) {
      return response.error();
    }
    const HttpResponse& http_response = response.value();

    DevicePoll poll;
    poll.interval = interval;
    if (http_response.status == 200) {
      auto root = JsonNode::Parse(http_response.body);
      if (!root) {
        return root.error();
      }
      int64_t id = 0;
      std::vector<JsonNode> scopes;
      if (!root.value().GetInt("id", &id) || !root.value().GetString("access_token", &poll.token.access_token) ||
          !root.value().GetString("device_id", &poll.token.device_id) ||
          !root.value().Member("scopes").Items(64, &scopes)) {
        return BadBody();
      }
      if (!IsTokenLike(poll.token.access_token, 8, 512) || poll.token.device_id.size() > 128) {
        return BadBody();
      }
      poll.token.id = id;
      for (const JsonNode& scope : scopes) {
        std::string value;
        if (!scope.StringValue(&value) || value.size() > 64) {
          return BadBody();
        }
        poll.token.scopes.push_back(value);
      }
      if (root.value().Member("expires_at").IsString()) {
        root.value().GetString("expires_at", &poll.token.expires_at);
      }
      poll.state = DevicePollState::Approved;
      return poll;
    }

    if (http_response.status == 400) {
      // The device flow reports its state as the "detail" of a 400.
      auto root = JsonNode::Parse(http_response.body);
      std::string detail;
      if (!root || !root.value().GetString("detail", &detail)) {
        return BadBody();
      }
      if (detail == "authorization_pending") {
        poll.state = DevicePollState::Pending;
      } else if (detail == "slow_down") {
        poll.state = DevicePollState::SlowDown;
        poll.interval = std::min<uint32_t>(interval + 5, 60);
      } else if (detail == "access_denied") {
        poll.state = DevicePollState::Denied;
      } else if (detail == "expired_token") {
        poll.state = DevicePollState::Expired;
      } else {
        return BadBody();
      }
      return poll;
    }
    return HttpStatusError(http_response.status);
  } catch (...) {
    return Error{ErrorCode::BadResponse, 0, "The request could not be completed."};
  }
}

Result<std::vector<Platform>> Client::ListPlatforms() {
  try {
    HttpRequest request;
    request.url = base_url_ + "/api/platforms";
    request.max_bytes = kMaxJsonResponseBytes;
    auto response = SendChecked(http_, options_, token_, request);
    if (!response) {
      return response.error();
    }
    if (response.value().status != 200) {
      return HttpStatusError(response.value().status);
    }
    auto root = JsonNode::Parse(response.value().body);
    if (!root) {
      return root.error();
    }
    return ParsePlatforms(root.value());
  } catch (...) {
    return Error{ErrorCode::BadResponse, 0, "The request could not be completed."};
  }
}

Result<RomPage> Client::ListRoms(const RomQuery& query) {
  try {
    if (query.limit < 1 || query.limit > 200 || query.search.size() > 200) {
      return Error{ErrorCode::InvalidInput, 0, "The page size must be 1 to 200 and the search at most 200 characters."};
    }
    std::string url = base_url_ + "/api/roms?limit=" + std::to_string(query.limit) +
                      "&offset=" + std::to_string(query.offset) +
                      "&with_char_index=false&with_rom_id_index=false&with_provider_metadata=false&with_total=true";
    if (query.platform_id) {
      url += "&platform_ids=" + std::to_string(*query.platform_id);
    }
    if (!query.search.empty()) {
      url += "&search_term=" + PercentEncode(query.search);
    }
    HttpRequest request;
    request.url = url;
    request.max_bytes = kMaxJsonResponseBytes;
    auto response = SendChecked(http_, options_, token_, request);
    if (!response) {
      return response.error();
    }
    if (response.value().status != 200) {
      return HttpStatusError(response.value().status);
    }
    auto root = JsonNode::Parse(response.value().body);
    if (!root) {
      return root.error();
    }
    RomPage page;
    page.offset = query.offset;
    std::vector<JsonNode> items;
    int64_t total = 0;
    if (!root.value().GetInt("total", &total) || total < 0 || !root.value().Member("items").Items(query.limit, &items)) {
      return BadBody();
    }
    page.total = static_cast<uint64_t>(total);
    for (const JsonNode& item : items) {
      auto rom = ParseRom(item, UrlOrigin(base_url_));
      if (!rom) {
        return rom.error();
      }
      page.items.push_back(rom.value());
    }
    return page;
  } catch (...) {
    return Error{ErrorCode::BadResponse, 0, "The request could not be completed."};
  }
}

Result<DownloadResult> Client::TransferFile(const std::string& url, const std::string& final_path, uint64_t expected_size,
                                            bool check_hash, HashKind hash_kind, const std::string& hash_value,
                                            uint64_t max_bytes, const ProgressFn& progress) {
  DownloadResult result;
  result.path = final_path;
  if (FileExists(final_path)) {
    result.already_present = true;
    result.size_bytes = FileSizeOrZero(final_path);
    return result;
  }

  const std::string part = final_path + ".part";
  uint64_t offset = FileSizeOrZero(part);
  if (expected_size > 0 && offset > expected_size) {
    RemoveFile(part);  // longer than the server's file: it cannot be a prefix of it
    offset = 0;
  }

  if (!(expected_size > 0 && offset == expected_size)) {
    HttpRequest request;
    request.url = url;
    request.output_path = part;
    request.resume_from = offset;
    request.max_bytes = max_bytes;
    request.progress = progress;
    auto response = SendChecked(http_, options_, token_, request);
    if (!response) {
      if (response.error().code == ErrorCode::TooLarge) {
        RemoveFile(part);
      }
      return response.error();
    }
    const HttpResponse& http_response = response.value();
    if (http_response.status == 416) {
      RemoveFile(part);
      return Error{ErrorCode::BadResponse, 416, "The server would not resume the file. The partial file was removed; try again."};
    }
    if (http_response.status != 200 && http_response.status != 206) {
      return HttpStatusError(http_response.status);
    }
    if (http_response.file_bytes == 0 && expected_size != 0) {
      RemoveFile(part);
      return BadBody();
    }
    if (expected_size > 0) {
      if (http_response.file_bytes > expected_size) {
        RemoveFile(part);
        return Error{ErrorCode::BadResponse, 0, "The file is larger than the server said. It was removed."};
      }
      if (http_response.file_bytes < expected_size) {
        // Stopped early: keep the part so the next call resumes it.
        return Error{ErrorCode::NoConnection, 0, "The download stopped early. It will resume next time."};
      }
    }
  }

  if (check_hash) {
    auto actual = HashFile(part, hash_kind);
    if (!actual) {
      return actual.error();
    }
    if (actual.value() != hash_value) {
      RemoveFile(part);
      return Error{ErrorCode::BadResponse, 0, "The file did not match the server's hash. It was removed."};
    }
  }

  if (FileExists(final_path)) {
    result.already_present = true;  // appeared during the transfer; leave it alone
    result.size_bytes = FileSizeOrZero(final_path);
    return result;
  }
  if (std::rename(part.c_str(), final_path.c_str()) != 0) {
    return Error{ErrorCode::DiskError, 0, "The finished file could not be moved into place."};
  }
  result.size_bytes = FileSizeOrZero(final_path);
  return result;
}

Result<DownloadResult> Client::DownloadRom(const Rom& rom, const std::string& directory, const ProgressFn& progress) {
  try {
    if (directory.empty() || directory.find('\0') != std::string::npos) {
      return Error{ErrorCode::InvalidInput, 0, "The download folder is not valid."};
    }
    // A multi-file game comes back as one zip named after the game.
    const std::string served_name = rom.multi_file ? WithoutExtension(rom.fs_name) + ".zip" : rom.fs_name;
    auto name = CheckFileName(served_name);
    if (!name) {
      return name.error();
    }
    const std::string final_path = JoinPath(directory, name.value());

    // Size and hash only apply to a single file: a zip's size and hash are not the game's.
    const uint64_t expected = rom.multi_file ? 0 : rom.size_bytes;
    HashKind kind = HashKind::Sha1;
    std::string hash;
    const bool check_hash = !rom.multi_file && PickHash(rom, &kind, &hash);
    const std::string url = base_url_ + "/api/roms/" + std::to_string(rom.id) + "/content/" +
                            PercentEncode(name.value()) + "?purpose=download";
    return TransferFile(url, final_path, expected, check_hash, kind, hash, rom.multi_file ? kMaxRomBytes : (expected > 0 ? expected : kMaxRomBytes), progress);
  } catch (...) {
    return Error{ErrorCode::BadResponse, 0, "The request could not be completed."};
  }
}

Result<std::vector<Save>> Client::ListSaves(int64_t rom_id) {
  try {
    HttpRequest request;
    request.url = base_url_ + "/api/saves?rom_id=" + std::to_string(rom_id);
    request.max_bytes = kMaxJsonResponseBytes;
    auto response = SendChecked(http_, options_, token_, request);
    if (!response) {
      return response.error();
    }
    if (response.value().status != 200) {
      return HttpStatusError(response.value().status);
    }
    auto root = JsonNode::Parse(response.value().body);
    if (!root) {
      return root.error();
    }
    std::vector<JsonNode> items;
    if (!root.value().Items(kMaxListItems, &items)) {
      return BadBody();
    }
    std::vector<Save> saves;
    for (const JsonNode& item : items) {
      Save save;
      bool bad = false;
      int64_t size = 0;
      if (!item.GetInt("id", &save.id) || !item.GetInt("rom_id", &save.rom_id) ||
          !item.GetString("file_name", &save.file_name) || !item.GetInt("file_size_bytes", &size) || size < 0 ||
          save.file_name.size() > kMaxStringBytes) {
        return BadBody();
      }
      save.size_bytes = static_cast<uint64_t>(size);
      OptionalString(item, "emulator", &save.emulator, &bad);
      OptionalString(item, "slot", &save.slot, &bad);
      OptionalString(item, "updated_at", &save.updated_at, &bad);
      if (bad) {
        return BadBody();
      }
      saves.push_back(save);
    }
    return saves;
  } catch (...) {
    return Error{ErrorCode::BadResponse, 0, "The request could not be completed."};
  }
}

Result<DownloadResult> Client::DownloadSave(const Save& save, const std::string& target_path, const ProgressFn& progress) {
  try {
    if (target_path.empty() || target_path.find('\0') != std::string::npos) {
      return Error{ErrorCode::InvalidInput, 0, "The save path is not valid."};
    }
    const std::string url = base_url_ + "/api/saves/" + std::to_string(save.id) + "/content";
    return TransferFile(url, target_path, save.size_bytes, false, HashKind::Sha1, "", kMaxSmallResponseBytes * 64, progress);
  } catch (...) {
    return Error{ErrorCode::BadResponse, 0, "The request could not be completed."};
  }
}

Result<Save> Client::UploadSave(int64_t rom_id, const std::string& local_path, const SaveUpload& upload) {
  try {
    auto name = CheckFileName(upload.file_name);
    if (!name) {
      return name.error();
    }
    if (upload.emulator.size() > 64 || upload.slot.size() > 64 || upload.device_id.size() > 128) {
      return Error{ErrorCode::InvalidInput, 0, "The emulator, slot or device value is too long."};
    }

    std::ifstream in(local_path, std::ios::binary);
    if (!in) {
      return Error{ErrorCode::DiskError, 0, "The save file could not be read."};
    }
    std::ostringstream buffer;
    buffer << in.rdbuf();
    const std::string data = buffer.str();
    if (data.size() > kMaxSaveUploadBytes) {
      return Error{ErrorCode::TooLarge, 0, "The save file is larger than this client will upload."};
    }

    // A boundary that does not occur in the file, so the framing cannot be broken.
    std::string boundary = "OnlineLibraryBoundary7d1f";
    while (data.find(boundary) != std::string::npos) {
      boundary += "x";
    }
    std::string body = "--" + boundary + "\r\nContent-Disposition: form-data; name=\"saveFile\"; filename=\"" +
                       name.value() + "\"\r\nContent-Type: application/octet-stream\r\n\r\n" + data + "\r\n--" +
                       boundary + "--\r\n";

    std::string url = base_url_ + "/api/saves?rom_id=" + std::to_string(rom_id);
    if (!upload.slot.empty()) {
      url += "&slot=" + PercentEncode(upload.slot);
    }
    if (!upload.emulator.empty()) {
      url += "&emulator=" + PercentEncode(upload.emulator);
    }
    if (!upload.device_id.empty()) {
      url += "&device_id=" + PercentEncode(upload.device_id);
    }
    // overwrite is left at the server's default (false): a newer save gives a 409.

    HttpRequest request;
    request.method = Method::Post;
    request.url = url;
    request.headers.push_back({"Content-Type", "multipart/form-data; boundary=" + boundary});
    request.body = body;
    request.max_bytes = kMaxSmallResponseBytes;
    auto response = SendChecked(http_, options_, token_, request);
    if (!response) {
      return response.error();
    }
    if (response.value().status != 200 && response.value().status != 201) {
      return HttpStatusError(response.value().status);
    }
    auto root = JsonNode::Parse(response.value().body);
    if (!root) {
      return root.error();
    }
    Save save;
    int64_t size = 0;
    bool bad = false;
    if (!root.value().GetInt("id", &save.id) || !root.value().GetInt("rom_id", &save.rom_id) ||
        !root.value().GetString("file_name", &save.file_name) || !root.value().GetInt("file_size_bytes", &size) || size < 0) {
      return BadBody();
    }
    save.size_bytes = static_cast<uint64_t>(size);
    OptionalString(root.value(), "emulator", &save.emulator, &bad);
    OptionalString(root.value(), "slot", &save.slot, &bad);
    OptionalString(root.value(), "updated_at", &save.updated_at, &bad);
    if (bad) {
      return BadBody();
    }
    return save;
  } catch (...) {
    return Error{ErrorCode::BadResponse, 0, "The request could not be completed."};
  }
}

}  // namespace OnlineLibrary::RomM
