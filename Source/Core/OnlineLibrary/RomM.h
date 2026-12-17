// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 Boto VR contributors

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "Common.h"
#include "Hash.h"

namespace OnlineLibrary::RomM {

struct ServerInfo {
  std::string version;
};

struct DeviceInfo {
  std::string client_device_identifier;  // stable per install, 1 to 255 chars
  std::string name;                      // shown on the RomM pairing page
  std::string client;                    // e.g. "example-client", 1 to 50 chars
  std::string platform;                  // optional, e.g. "steamframe"
  std::string client_version;            // optional
};

struct DeviceAuthStart {
  std::string device_code;               // secret, for polling only
  std::string user_code;                 // short code the user can type
  std::string verification_url;          // full URL to open or turn into a QR code
  uint32_t expires_in = 0;               // seconds
  uint32_t interval = 5;                 // seconds between polls
};

struct Token {
  std::string access_token;              // secret, store it on the host side only
  int64_t id = 0;
  std::string device_id;
  std::vector<std::string> scopes;
  std::string expires_at;                // ISO 8601, empty when it never expires
};

enum class DevicePollState {
  Pending,    // the user has not answered yet; poll again after `interval`
  SlowDown,   // polled too fast; `interval` is already raised by 5 seconds
  Denied,     // the user refused the request
  Expired,    // the code ran out or was used; start again
  Approved,   // `token` is set
};

struct DevicePoll {
  DevicePollState state = DevicePollState::Pending;
  uint32_t interval = 5;
  Token token;
};

struct Platform {
  int64_t id = 0;
  std::string slug;
  std::string fs_slug;
  std::string name;
  int64_t rom_count = 0;
};

struct RomFile {
  int64_t id = 0;
  std::string file_name;
  uint64_t size_bytes = 0;
};

struct Rom {
  int64_t id = 0;
  int64_t platform_id = 0;
  std::string name;
  std::string fs_name;                   // file name on the server, extension included
  uint64_t size_bytes = 0;               // fs_size_bytes; 0 when unknown
  std::string md5;                       // lower-case hex, empty when not given
  std::string sha1;
  std::string crc32;
  std::string cover_url;                 // absolute, empty when not given. Needs the token to fetch.
  // A game with several files (bin/cue, m3u, disc sets). RomM serves it as one zip,
  // so the download is a zip named "<fs_name without extension>.zip" and the hashes do not apply.
  bool multi_file = false;
  std::vector<RomFile> files;
};

struct RomQuery {
  std::optional<int64_t> platform_id;
  std::string search;                    // optional, at most 200 chars
  uint32_t limit = 50;                   // 1 to 200
  uint32_t offset = 0;
};

struct RomPage {
  uint64_t total = 0;
  uint32_t offset = 0;
  std::vector<Rom> items;
};

struct Save {
  int64_t id = 0;
  int64_t rom_id = 0;
  std::string file_name;
  uint64_t size_bytes = 0;
  std::string emulator;                  // empty when none
  std::string slot;                      // empty when none
  std::string updated_at;                // ISO 8601
};

struct SaveUpload {
  std::string file_name;                 // name to store on the server, 1 to 200 chars
  std::string emulator;                  // optional, e.g. "mednafen_psx_hw"
  std::string slot;                      // optional, e.g. "autosave"
  std::string device_id;                 // optional, from DeviceAuthStart's token
};

struct DownloadResult {
  std::string path;                      // the final file, set when the transfer completed or it was already there
  bool already_present = false;          // true when a file with that name existed; nothing was downloaded
  uint64_t size_bytes = 0;
};

// The server's public API as one client. Not thread-safe; the host runs calls on its own thread.
class Client {
 public:
  // Normalises the address and checks it. Fails with Insecure for plain http unless allowed.
  static Result<Client> Create(const std::string& server_address, HttpFn http,
                               const ClientOptions& options = {});

  // Stores a token the user pasted. Rejects anything that is not one printable token-like word.
  Status SetToken(const std::string& token);
  // Checks the stored token against the server (GET /api/platforms). Needs platforms.read.
  Status CheckToken();

  const std::string& base_url() const { return base_url_; }

  // Unauthenticated: GET /api/heartbeat.
  Result<ServerInfo> Heartbeat();

  // Device sign-in: POST /api/auth/device/init. Asks only for `scopes`, which should be
  // me.read, roms.read, platforms.read, plus assets.read and assets.write only for save sync.
  Result<DeviceAuthStart> StartDeviceAuth(const DeviceInfo& device, const std::vector<std::string>& scopes);
  // POST /api/auth/device/token. Call it every `interval` seconds; use the returned interval.
  Result<DevicePoll> PollDeviceAuth(const std::string& device_code, uint32_t interval);

  Result<std::vector<Platform>> ListPlatforms();
  Result<RomPage> ListRoms(const RomQuery& query);

  // Downloads into `directory` (host path). Never overwrites: if the final file exists, it
  // reports already_present. Resumes a leftover ".part" file with a Range request, checks the
  // size, checks the server's hash when there is one, then renames into place.
  Result<DownloadResult> DownloadRom(const Rom& rom, const std::string& directory, const ProgressFn& progress);

  // Saves. No sync decisions are made here: list, download to a host path, or upload as new.
  Result<std::vector<Save>> ListSaves(int64_t rom_id);
  // Downloads to `target_path` (host path, the final file). Same rules as DownloadRom.
  Result<DownloadResult> DownloadSave(const Save& save, const std::string& target_path, const ProgressFn& progress);
  // Uploads `local_path` as a new save version. Never overwrites: a conflict returns Conflict.
  Result<Save> UploadSave(int64_t rom_id, const std::string& local_path, const SaveUpload& upload);

 private:
  Client(std::string base_url, HttpFn http, ClientOptions options);

  // Shared by roms and saves: resume into "<final>.part", check size and hash, then rename.
  Result<DownloadResult> TransferFile(const std::string& url, const std::string& final_path, uint64_t expected_size,
                                      bool check_hash, HashKind hash_kind, const std::string& hash_value,
                                      uint64_t max_bytes, const ProgressFn& progress);

  std::string base_url_;
  HttpFn http_;
  ClientOptions options_;
  std::string token_;
};

}  // namespace OnlineLibrary::RomM
