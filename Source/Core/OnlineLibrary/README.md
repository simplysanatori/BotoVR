# OnlineLibrary

A small C++20 library for two web services: RomM (my self-hosted ROM manager) and SteamGridDB (game artwork). Boto VR, Azahar VR and PSXR use the same files unedited. The library depends on the standard library and one vendored JSON header (picojson, BSD licence, in `third_party/picojson/`). It has no Dolphin code, no threads and no global state.

It does no HTTP itself. Each emulator gives it a function that makes one request, so the emulator keeps its own network stack, certificates and proxy settings.

## What it does not do

- It does not sync saves. Listing, downloading and uploading as a new version are all it does. Deciding which save wins belongs to the host, and that is not written yet.
- It does not overwrite or delete anything on the server or on disk.
- It does not run threads. Every call blocks, so the host calls it on its own thread.
- It does not look up `$HOME`, XDG folders or symlinks. Every path comes from the host.
- I have not tested it against a real RomM server or a real SteamGridDB key. The tests use a fake server and fake JSON.

## How an emulator plugs it in

Add the folder to CMake and link `OnlineLibrary`. Then give it your HTTP function:

```cpp
#include "RomM.h"

OnlineLibrary::HttpResponse MyHttp(const OnlineLibrary::HttpRequest& request) {
  // Send request.method, request.url, request.headers and request.body.
  // If request.output_path is set, stream the body into that file (append when
  // request.resume_from > 0, sending "Range: bytes=N-"). Stop at request.max_bytes.
  // Call request.progress as you go; if it returns false, stop and set failure = Cancelled.
  // Do not follow redirects. Fill in status, headers, body (or file_bytes) and failure.
  return {};
}

auto client = OnlineLibrary::RomM::Client::Create("romm.example.net", MyHttp, {/*allow_plain_http=*/false});
```

The host owns the token. Store it wherever the emulator keeps secrets, and pass it back in with `SetToken()` at start-up.

## Host contract

- Do not follow redirects. The library follows one only to the same origin (scheme, host and port). Any other redirect returns `Redirect` before anything is sent there, so the token stays on the server.
- Enforce `max_bytes` yourself. The library checks sizes again after the transfer.
- Write `output_path` only for a 2xx answer. A 200 answer to a Range request means you restarted the file, so truncate it.
- Report transport problems in `failure`: `NoConnection`, `Cancelled`, `DiskError`, `TooLarge`, or `Other`.
- Do not log headers or bodies. They carry the token.

## Errors

Every call returns a `Result<T>` (a value or an `Error`) and never throws. The error codes are `NoConnection`, `Unauthorized`, `Forbidden`, `NotFound`, `RateLimited`, `BadResponse`, `Cancelled`, `DiskError`, `Conflict`, `Insecure`, `InvalidInput`, `Redirect` and `TooLarge`. Error messages never contain a token or a key. Server text is cut to 300 printable characters.

## Plain http and certificates

Plain http is refused with `Insecure` unless the host sets `allow_plain_http`. That is the host's policy, and the library never relaxes certificate checks. If a server uses a self-signed certificate, the host's HTTP has to be told to trust it. The library does not do that for you.

## RomM

Read from the RomM `master` branch, commit `215356bb` (16 December 2026). The latest release at that time was 5.5.2, and the heartbeat reports the version. The routes are under `/api`:

| Call | Route | Scope |
|---|---|---|
| `Heartbeat` | `GET /api/heartbeat` | none |
| `StartDeviceAuth` | `POST /api/auth/device/init` | none |
| `PollDeviceAuth` | `POST /api/auth/device/token` | none |
| `CheckToken`, `ListPlatforms` | `GET /api/platforms` | platforms.read |
| `ListRoms` | `GET /api/roms` | roms.read |
| `DownloadRom` | `GET /api/roms/{id}/content/{name}` | roms.read |
| `ListSaves`, `DownloadSave`, `UploadSave` | `/api/saves` | assets.read, assets.write |

Device sign-in asks only for the scopes the host passes in. I use `me.read`, `roms.read` and `platforms.read`. Add `assets.read` and `assets.write` only when the host wants save sync. The server refuses any other scope.

The device flow:

- `StartDeviceAuth` gives a `user_code` and a `verification_url`. Show the URL as a QR code and the code as text.
- `PollDeviceAuth` returns `Pending`, `SlowDown` (the interval is already raised by 5 seconds), `Denied`, `Expired` or `Approved`. Poll again after `interval` seconds.
- A pasted client token goes straight to `SetToken()`, then `CheckToken()` checks it.

ROM lists are paged (up to 200 at a time) and can be searched by name. The library asks for no provider metadata and no index, to keep responses small. Each ROM has its id, names, size, the server's hashes (SHA-1, MD5 and CRC32 when given), a cover URL and its file list. The cover from `path_cover_large` needs the token, so the host has to fetch it with the token. The external cover URL does not.

Multi-file games: RomM serves a game with several files (bin/cue, m3u, discs) as one zip. `DownloadRom` names it `<game name without extension>.zip`. The size and hash checks do not apply to that zip, so `multi_file` is set and the hashes are ignored. The platform map (RomM slug to the host's systems) is the host's job.

Downloads go to `<name>.part` first. A `.part` file left from a dropped connection is resumed with a Range request. The file is checked against the server's size, then against its hash, then renamed into place. A file that is already there is never overwritten: the result says `already_present` and nothing is sent.

Names from the server are checked before they become paths. Path separators, `..`, NUL, control characters, drive letters, `:`, Windows reserved names (CON, NUL, COM1 and so on), names with a leading or trailing dot or space, and names over 200 bytes are all refused.

### Saves and conflicts

RomM keeps saves in slots. A slot has a separate history for each emulator and core. Each save also records, for each device, when that device last synced it (`device_syncs`, with `is_current` and `is_untracked`). On upload, RomM returns 409 if the slot or save changed since the device last synced it and `overwrite` is false. That is what `Conflict` means here. The library never sends `overwrite=true`. What to do about a conflict is the host's decision.

## SteamGridDB

Read from the API v2 docs and my own notes. The docs page on the site is rendered by script, so I could not check every parameter against it. I need to check that before I rely on it.

- `CheckKey()` asks the autocomplete route for "portal". A 401 means the key is wrong.
- `FindGame()` matches on a normalised title: lower case, bracketed tags such as `(USA)` and `[!]` removed, `&` read as "and", punctuation read as spaces, a leading "the", "a" or "an" dropped, and a trailing ", The" moved to the front. Accented names are not folded, so "Pokémon" and "Pokemon" do not match. If more than one game has the same normalised name, the result is nothing. A wrong cover is worse than none.
- `ListGrids()` asks for 600x900 static grids with `nsfw=false` and `humor=false`, then checks those flags, the image type and the host again on this side.
- `BestGrid()` picks by style, in this order: `alternate`, `no_logo`, `white_logo`, `materials`, `blurred`. I put the clean-looking art first. That is my choice, not a rule from SteamGridDB. Unknown styles are not used. Among equal styles, the server's order wins.
- `DownloadPicture()` takes PNG or JPEG only, with a cap of 8 MiB by default. It sends the key only to the API, never to the picture host, and only accepts picture hosts under steamgriddb.com.

## Files

- `Common.h`, `Common.cpp`: result type, errors, the HTTP types, URL and file-name checks, redaction.
- `Hash.h`, `Hash.cpp`: CRC32, MD5 and SHA-1, streamed.
- `Json.h`, `Json.cpp`: the only file that includes picojson. The header does not expose it.
- `RomM.h`, `RomM.cpp`: the RomM client.
- `SteamGridDB.h`, `SteamGridDB.cpp`: the SteamGridDB client.
- `third_party/picojson/`: picojson header and its licence. The copy is from the Boto VR Externals folder, unchanged.
- `tests/`: unit tests, a live test and the test helpers. The live test runs `fake_romm_server.py` and a curl-based host adapter. Both are test-only.

## Tests

```
cmake -S Source/Core/OnlineLibrary -B build -DONLINELIBRARY_BUILD_TESTS=ON \
      -DONLINELIBRARY_GTEST_DIR=/path/to/gtest
cmake --build build --target OnlineLibraryTests
./build/OnlineLibraryTests
```

I ran it with GCC and with `-fsanitize=address,undefined`. Both builds passed all 62 tests with no warnings under `-Wall -Wextra`. The live test needs `python3` and `curl`, and it skips when they are missing.

## Licence

The library files are GPL-2.0-or-later. The vendored picojson keeps its own BSD licence.
