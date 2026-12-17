# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 Boto VR contributors
#
# A tiny fake of the RomM endpoints used by the live test. Test-only; run with python3 -I.
# Tokens and devices here are made up.

import http.server
import json
import sys
import urllib.parse

PORT = int(sys.argv[1])
TOKEN = "rmm_LIVE_token_0042"
PAYLOAD = bytes((i * 7) % 256 for i in range(5000))
ROMS = [
    {"id": 2, "platform_id": 7, "name": "Sample Game", "fs_name": "Sample Game (USA).bin",
     "fs_size_bytes": 5000, "sha1_hash": "daf3880d2a5190735a0b37924dc3d98969008723",
     "md5_hash": "a639f24b2f2ecd1457eec6a7af942894", "crc_hash": "b641f5c8",
     "path_cover_large": "/assets/romm/cover.png", "url_cover": None,
     "has_multiple_files": False, "files": []},
    {"id": 4, "platform_id": 7, "name": "Hostile", "fs_name": "../../evil.nes",
     "fs_size_bytes": 10, "sha1_hash": None, "md5_hash": None, "crc_hash": None,
     "path_cover_large": None, "url_cover": None, "has_multiple_files": False, "files": []},
]
state = {"polls": 0, "broke": False, "saves": []}


class Handler(http.server.BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def authorized(self):
        return self.headers.get("Authorization") == "Bearer " + TOKEN

    def send_json(self, code, obj):
        body = json.dumps(obj).encode()
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def read_body(self):
        length = int(self.headers.get("Content-Length", "0"))
        return self.rfile.read(length)

    def do_GET(self):
        parts = urllib.parse.urlsplit(self.path)
        query = urllib.parse.parse_qs(parts.query)
        path = urllib.parse.unquote(parts.path)
        if path == "/api/heartbeat":
            return self.send_json(200, {"VERSION": "5.5.2", "SYSTEM": {}})
        if not self.authorized():
            return self.send_json(401, {"detail": "Not authenticated"})
        if path == "/api/platforms":
            return self.send_json(200, [{"id": 7, "slug": "nes", "fs_slug": "nes", "name": "NES", "rom_count": 2}])
        if path == "/api/roms":
            items = ROMS
            if "platform_ids" in query:
                items = [r for r in ROMS if str(r["platform_id"]) in query["platform_ids"]]
            if "search_term" in query:
                items = [r for r in items if query["search_term"][0].lower() in r["name"].lower()]
            return self.send_json(200, {"items": items, "total": len(items), "limit": 50, "offset": 0})
        if path == "/api/roms/2/content/Sample Game (USA).bin":
            return self.serve_rom()
        if path == "/api/saves":
            return self.send_json(200, [{"id": s["id"], "rom_id": 2, "file_name": s["file_name"],
                                         "file_size_bytes": len(s["data"]), "emulator": s["emulator"],
                                         "slot": s["slot"], "updated_at": "2026-12-16T10:00:00Z"}
                                        for s in state["saves"]])
        return self.send_json(404, {"detail": "Not found"})

    def serve_rom(self):
        range_header = self.headers.get("Range")
        if range_header is None and not state["broke"]:
            # Drop the connection after 1000 bytes once, so the client has to resume.
            state["broke"] = True
            self.send_response(200)
            self.send_header("Content-Length", str(len(PAYLOAD)))
            self.end_headers()
            self.wfile.write(PAYLOAD[:1000])
            self.wfile.flush()
            self.close_connection = True
            return
        start = 0
        code = 200
        if range_header:
            start = int(range_header.split("=")[1].split("-")[0])
            code = 206
        if start >= len(PAYLOAD):
            return self.send_json(416, {"detail": "Range not satisfiable"})
        body = PAYLOAD[start:]
        self.send_response(code)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_POST(self):
        parts = urllib.parse.urlsplit(self.path)
        query = urllib.parse.parse_qs(parts.query)
        body = self.read_body()
        path = urllib.parse.unquote(parts.path)
        if path == "/api/auth/device/init":
            return self.send_json(201, {"device_code": "dc_live_0123456789", "user_code": "LIVE-1234",
                                        "verification_path": "/pair/device",
                                        "verification_path_complete": "/pair/device?user_code=LIVE-1234",
                                        "expires_in": 600, "interval": 1})
        if path == "/api/auth/device/token":
            state["polls"] += 1
            if state["polls"] == 1:
                return self.send_json(400, {"detail": "authorization_pending"})
            return self.send_json(200, {"id": 9, "access_token": TOKEN, "device_id": "dev-live",
                                        "scopes": ["me.read", "roms.read", "platforms.read"], "expires_at": None})
        if path == "/api/saves":
            if not self.authorized():
                return self.send_json(401, {"detail": "Not authenticated"})
            slot = query.get("slot", [None])[0]
            if slot and any(s["slot"] == slot for s in state["saves"]) and query.get("overwrite", ["false"])[0] != "true":
                return self.send_json(409, {"detail": "The slot changed since the device last synced it."})
            start = body.find(b"\r\n\r\n") + 4
            end = body.rfind(b"\r\n--")
            data = body[start:end]
            save = {"id": 100 + len(state["saves"]), "data": data, "file_name": "upload.sav",
                    "emulator": query.get("emulator", [None])[0], "slot": slot}
            state["saves"].append(save)
            return self.send_json(201, {"id": save["id"], "rom_id": 2, "file_name": "upload.sav",
                                        "file_size_bytes": len(data), "emulator": save["emulator"],
                                        "slot": slot, "updated_at": "2026-12-16T10:00:00Z"})
        return self.send_json(404, {"detail": "Not found"})


server = http.server.ThreadingHTTPServer(("127.0.0.1", PORT), Handler)
server.serve_forever()
