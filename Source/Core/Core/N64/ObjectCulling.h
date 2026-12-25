// Copyright 2026 Boto VR contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <span>
#include <string_view>
#include <vector>

#include <boto/boto_n64.h>

#include "Common/CommonTypes.h"

// Games leave out the objects that are outside their own camera's view, about 45 degrees of it. In
// Immersive the player sees far more than that, so trees, signs and enemies were missing beside it.
namespace N64
{
// Whether there is a code to look for in this game.
bool HasObjectCulling(std::string_view game_code);

// The lines that make the game draw its objects wherever they are, or none when the game's check
// isn't in its memory (not loaded yet, or a hack that has another). `memory`: the console's, with
// the bytes of each word turned around, as boto_n64_memory gives it.
std::vector<BotoN64Code> FindObjectCulling(std::string_view game_code, std::span<const u8> memory);
}  // namespace N64
