#!/usr/bin/env python3
# Copyright 2026 Boto VR contributors
# SPDX-License-Identifier: GPL-2.0-or-later
"""Writes the lists of codes for N64 games in Data/Sys/GameMods:

n64-cheats.txt      mupen64plus' cheats, as they are.
n64-code-files.tsv  what can be downloaded for a game: Project64's enhancements, and Project64's or
                    libretro's cheats for a game that mupen64plus has none for.
n64-mods.json       of n64-game-fixes' list, what Boto VR can use and does not get from a download.

MUPEN, PROJECT64 and LIBRETRO are checkouts of mupen64plus-core, project64 and libretro-database at
the commits that FIXES (n64-game-fixes) has in its indexes:

    python3 Tools/make-n64-codes.py --mupen MUPEN --project64 PROJECT64 --libretro LIBRETRO \\
        --fixes FIXES
"""

import argparse
import hashlib
import json
import os
import re
import shutil
import urllib.parse

OUT = "Data/Sys/GameMods"
# Tetrisphere has one of 7195, which are each tile of its levels.
MOST_CODES = 1000


def read(path):
    with open(path, encoding="utf-8", errors="replace") as file:
        return file.read()


def line_type(line):
    """What a line is, or None if Boto VR (Core/N64/GameShark.cpp) does not take it."""
    match = re.match(r"([0-9A-Fa-f]{8}) ([0-9A-Fa-f?]{4})", line)
    if not match:
        return None
    address = int(match[1], 16)
    kind = address >> 24
    if address >> 16 == 0x5000:
        return "repeat" if address & 0xFF00 and "?" not in match[2] else None
    if kind not in (0x80, 0x81, 0xA0, 0xA1, 0xF0, 0xF1, 0xD0, 0xD1, 0xD2, 0xD3):
        return None
    if address & 0xFFFFFF >= 0x800000 or (kind & 1 and address & 1):
        return None
    return "condition" if kind >> 4 == 0xD else "write"


def is_usable(lines):
    types = [line_type(line) for line in lines]
    return bool(types) and None not in types and types[-1] == "write"


def project64_codes(text):
    """The name and lines of each code that is not for another emulator's video plugin."""
    codes = []
    for block in re.split(r"^\$", text, flags=re.M)[1:]:
        name, *lines = block.splitlines()
        if any(line.startswith("PluginList=") for line in lines):
            continue
        codes.append((name, [line for line in lines if re.match(r"[0-9A-Fa-f]{8} ", line)]))
    return codes


def libretro_codes(text):
    codes = []
    for code in re.findall(r'^cheat\d+_code = "(.*)"', text, flags=re.M):
        words = re.split(r"[ +]+", code.strip())
        codes.append(("", [" ".join(words[i : i + 2]) for i in range(0, len(words), 2)]))
    return codes


def describe(kind, names):
    """What the menu says of a file."""
    if kind == "cht":
        return "1 cheat" if len(names) == 1 else f"{len(names)} cheats"
    names = list(dict.fromkeys(name.replace("\\", ": ").strip() for name in names))
    more = len(names) - 3
    return ", ".join(names[:3]) + (f" and {more} more" if more > 0 else "")


def index(fixes, source):
    """(commit, rows of a source's index in n64-game-fixes)"""
    lines = read(f"{fixes}/cheats/{source}-index.tsv").splitlines()
    commit = next(line.split()[1] for line in lines if line.startswith("commit "))
    rows = [line.split("\t") for line in lines if line.count("\t") >= 7]
    return commit, [row for row in rows if len(row[2]) == 21]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("mupen", "project64", "libretro", "fixes"):
        parser.add_argument(f"--{name}", required=True)
    args = parser.parse_args()

    shutil.copyfile(f"{args.mupen}/data/mupencheat.txt", f"{OUT}/n64-cheats.txt")
    known = set(re.findall(r"^crc (\S+-\S+-C:\S+)", read(f"{OUT}/n64-cheats.txt"), flags=re.M))

    def is_known(rom_id):
        crcs = rom_id[5:]
        return f"{crcs[:8]}-{crcs[8:]}-C:{ord(rom_id[3]):02X}" in known

    files = {}  # by game and kind
    commits = {}

    def add(source, root, rows, kind, get_codes):
        for row in rows:
            rom_id, path = row[2], row[6]
            if (rom_id, "cheats" if kind == "cht" else kind) in files:
                continue
            with open(f"{root}/{path}", "rb") as file:
                data = file.read()
            digest = hashlib.sha256(data).hexdigest()
            if digest != row[5]:
                raise SystemExit(f"{path} is not the file of the index")
            names = [name for name, lines in get_codes(data.decode("utf-8", "replace"))
                     if is_usable(lines)]
            if 0 < len(names) <= MOST_CODES:
                files[rom_id, "cheats" if kind == "cht" else kind] = (
                    source, kind, digest, urllib.parse.quote(path), describe(kind, names))

    commits["project64"], rows = index(args.fixes, "project64")
    enhancements = [row for row in rows if "/Enhancements/" in row[6]]
    cheats = [row for row in rows if "/Cheats/" in row[6] and not is_known(row[2])]
    # Two files for one game: the longer list.
    cheats.sort(key=lambda row: -int(row[3]))
    add("project64", args.project64, enhancements, "enh", project64_codes)
    add("project64", args.project64, cheats, "cht", project64_codes)
    commits["libretro"], rows = index(args.fixes, "libretro")
    add("libretro", args.libretro, [row for row in rows if not is_known(row[2])], "cht",
        libretro_codes)

    repositories = {"project64": "project64/project64", "libretro": "libretro/libretro-database"}
    with open(f"{OUT}/n64-code-files.tsv", "w", encoding="utf-8", newline="\n") as file:
        file.write("# Written by Tools/make-n64-codes.py: which file has codes for a game.\n"
                   "# Game, source, kind, SHA-256, path, what is in it. They are downloaded from\n"
                   "# Project64 (GPL-2.0) and libretro-database (CC-BY-SA-4.0) and not copied here.\n")
        for source, repository in repositories.items():
            url = f"https://raw.githubusercontent.com/{repository}/{commits[source]}/"
            file.write(f"!\t{source}\t{url}\n")
        for (rom_id, _), row in sorted(files.items()):
            file.write("\t".join((rom_id, *row)) + "\n")

    mods = []
    for mod in json.loads(read(f"{args.fixes}/catalog/mods.json"))["mods"]:
        if mod["kind"] == "rom_patch" and mod.get("format") == "xdelta" and mod.get("file"):
            mods.append(mod)
        # Project64's come with its download. The others need another emulator's speed setting.
        elif (mod["kind"] == "gameshark" and mod["ids"] and mod["licence"] != "GPL-2.0" and
              "200%" not in mod["name"] and is_usable(mod["lines"])):
            mods.append(mod)
    # The mods that are here and not in the list yet stay.
    path = f"{OUT}/n64-mods.json"
    ids = {mod["id"] for mod in mods}
    mods = [mod for mod in json.loads(read(path))["mods"]
            if mod["kind"] == "rom_patch" and mod["id"] not in ids] + mods
    with open(path, "w", encoding="utf-8", newline="\n") as file:
        json.dump({"schema": 1, "mods": mods}, file, indent=1, ensure_ascii=False)
        file.write("\n")
    print(len(known), "games with cheats,", len(files), "files to download,", len(mods), "mods")


main()
