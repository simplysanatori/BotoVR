/* Copyright 2026 Boto VR
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * What Cemu's own files call where they would use a window, or end the program (BOTO_HOST). */

#pragma once

#include <cstdint>
#include <vulkan/vulkan_core.h>

namespace BotoHost
{
/* In place of one made from a window. */
VkSurfaceKHR CreateSurface(bool gamepad);

/* In place of exit(): the game can't go on. On the thread that starts the game. */
[[noreturn]] void GameFailed(const char* why);

/* The game asks for another one (or itself again), or ends. On threads of their own. */
void RelaunchTitle(uint64_t title_id);
void TitleExited(int32_t status);
}  // namespace BotoHost
