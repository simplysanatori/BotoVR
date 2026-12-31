// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <functional>
#include <string>

#include "Common/CommonTypes.h"

namespace GameMods::Internal
{
// 7z and rar where there is no bsdtar (Android). Into the folder `dir`: files and folders only, and
// only with safe names. `progress`: bytes read of the archive and all of them. Returns "" or a
// sentence for the player.
std::string ExtractWithLibarchive(const std::string& archive, const std::string& dir,
                                  const std::function<bool()>& stopped,
                                  const std::function<void(u64, u64)>& progress);
}  // namespace GameMods::Internal
