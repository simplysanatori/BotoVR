#!/usr/bin/env python3
# Copyright 2026 Boto VR contributors
# SPDX-License-Identifier: GPL-2.0-or-later
"""A RomM server with made-up games, as 5.5.2 answers, for UnitTests' RomMSession.EndToEnd.

  Tools/fake-romm.py 8972 &
  BOTOVR_ROMM_TEST=http://127.0.0.1:8972 Binaries/Tests/tests --gtest_filter='RomMSession.*'

Sign-in is allowed at the third question. The first download of a game is cut off in the middle.
/test/revoke takes the token back; /test/log is what was asked."""
import hashlib, json, sys, time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, unquote, urlparse

TOKEN = "rmm_" + "ab" * 32
BIG = bytes(range(256)) * 4096 * 4  # 4 MB
GAMES = {1: [(10 + i, f"GC Game {i:02}", f"GC Game {i:02} (USA).rvz") for i in range(8)]
            + [(90, "Zipped Game", "Zipped Game.zip")],
         2: [(50, "Wii Game", "Wii Game.wbfs")],
         4: [(60, "N64 Game", "N64 Game.z64")],
         5: [(70, "Wii U Game", "Wii U Game (USA).wua"), (71, "Wii U Folder", "Wii U Folder")]}
state = {"polls": 0, "revoked": False, "cut": set(), "log": []}


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *_):
        pass

    def answer(self, code, value):
        body = json.dumps(value).encode()
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def allowed(self):
        if self.headers.get("Authorization") == "Bearer " + TOKEN and not state["revoked"]:
            return True
        self.answer(401, {"detail": "Invalid token"})
        return False

    def do_POST(self):
        path = urlparse(self.path).path
        body = json.loads(self.rfile.read(int(self.headers.get("Content-Length", 0))) or b"{}")
        state["log"].append(f"POST {path}")
        if path == "/api/auth/device/init":
            need = ("client_device_identifier", "name", "client", "requested_scopes")
            if not all(body.get(k) for k in need):
                return self.answer(422, {"detail": "missing"})
            state.update(polls=0, revoked=False)
            return self.answer(200, {
                "device_code": "d" * 64, "user_code": "ABCD2345", "verification_path": "/pair/device",
                "verification_path_complete": "/pair/device?user_code=ABCD2345",
                "expires_in": 600, "interval": 1})
        if path == "/api/auth/device/token":
            state["polls"] += 1
            if state["polls"] < 3:
                return self.answer(400, {"detail": "authorization_pending"})
            return self.answer(200, {"access_token": TOKEN, "id": 1, "name": "Boto VR",
                                     "device_id": "dev", "scopes": ["roms.read"], "expires_at": None})
        self.answer(404, {"detail": "Not Found"})

    def do_GET(self):
        url = urlparse(self.path)
        query = parse_qs(url.query)
        state["log"].append(f"GET {url.path} {self.headers.get('Range', '')}".strip())
        if url.path == "/test/revoke":
            state["revoked"] = True
            return self.answer(200, {})
        if url.path == "/test/log":
            return self.answer(200, state["log"])
        if url.path == "/api/heartbeat":
            return self.answer(200, {"SYSTEM": {"VERSION": "5.5.2"}})
        if not self.allowed():
            return
        if url.path == "/api/platforms":
            return self.answer(200, [
                {"id": 1, "slug": "ngc", "fs_slug": "gc", "name": "Nintendo GameCube", "rom_count": 9},
                {"id": 2, "slug": "wii", "fs_slug": "wii", "name": "Wii", "rom_count": 1},
                {"id": 3, "slug": "snes", "fs_slug": "snes", "name": "SNES", "rom_count": 4},
                {"id": 4, "slug": "n64", "fs_slug": "n64", "name": "Nintendo 64", "rom_count": 1},
                {"id": 5, "slug": "wiiu", "fs_slug": "wiiu", "name": "Wii U", "rom_count": 2}])
        if url.path == "/api/roms":
            games = GAMES.get(int(query["platform_ids"][0]), [])
            word = query.get("search_term", [""])[0].lower()
            games = [g for g in games if word in g[1].lower()]
            at, limit = int(query["offset"][0]), int(query["limit"][0])
            platform = int(query["platform_ids"][0])
            return self.answer(200, {"total": len(games), "limit": limit, "offset": at, "items": [
                {"id": i, "platform_id": platform, "name": name, "fs_name": file,
                 "fs_size_bytes": len(BIG), "md5_hash": hashlib.md5(BIG).hexdigest(),
                 "sha1_hash": hashlib.sha1(BIG).hexdigest(), "crc_hash": None,
                 "has_multiple_files": False, "path_cover_large": None, "url_cover": None, "files": []}
                for i, name, file in games[at:at + limit]]})
        parts = url.path.split("/")
        if len(parts) == 6 and parts[:3] == ["", "api", "roms"] and parts[4] == "content":
            return self.content(int(parts[3]), unquote(parts[5]))
        self.answer(404, {"detail": "Not Found"})

    def content(self, rom, name):
        if not any(i == rom and file == name for g in GAMES.values() for i, _, file in g):
            return self.answer(404, {"detail": "Not Found"})
        start = 0
        if text := self.headers.get("Range"):
            start = int(text.removeprefix("bytes=").rstrip("-"))
        self.send_response(206 if start else 200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Length", str(len(BIG) - start))
        if start:
            self.send_header("Content-Range", f"bytes {start}-{len(BIG) - 1}/{len(BIG)}")
        self.end_headers()
        cut = rom not in state["cut"]
        state["cut"].add(rom)
        end = len(BIG) // 2 if cut else len(BIG)
        try:
            for at in range(start, end, 65536):
                self.wfile.write(BIG[at:min(at + 65536, end)])
                time.sleep(0.01)
        except OSError:
            pass
        if cut:
            self.close_connection = True


ThreadingHTTPServer(("127.0.0.1", int(sys.argv[1])), Handler).serve_forever()
