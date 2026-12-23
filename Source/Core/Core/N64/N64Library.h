// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <span>
#include <string>

#include <boto/boto_n64.h>

namespace Common
{
class DynamicLibrary;
}

// libboto-n64, which runs N64 games. It is a file of its own beside Boto, and Boto runs without it.
namespace N64
{
struct Library
{
  decltype(&boto_n64_open) open = nullptr;
  decltype(&boto_n64_run_frame) run_frame = nullptr;
  decltype(&boto_n64_save_state) save_state = nullptr;
  decltype(&boto_n64_load_state) load_state = nullptr;
  decltype(&boto_n64_reset) reset = nullptr;
  decltype(&boto_n64_set_cheats) set_cheats = nullptr;
  decltype(&boto_n64_memory) memory = nullptr;
  decltype(&boto_n64_error) error = nullptr;
  decltype(&boto_n64_frame_rate) frame_rate = nullptr;
  decltype(&boto_n64_close) close = nullptr;
};

// The first of these folders that has the file. False: `error` is for the player.
bool LoadLibraryFrom(std::span<const std::string> folders, Common::DynamicLibrary* handle,
                     Library* library, std::string* error);

// The one beside the program or in its lib folder. It stays loaded once it was. Any thread.
const Library* GetLibrary(std::string* error);

// Why no N64 game can start now, for the player, or empty. Host thread.
std::string GetBootError();
}  // namespace N64
