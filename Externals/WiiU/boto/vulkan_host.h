/* Copyright 2026 Boto VR
 * SPDX-License-Identifier: GPL-2.0-or-later */

#pragma once

#include "boto_wiiu.h"

/* Cemu calls Vulkan through one table of pointers. This fills it in with Boto's device: what would make or
 * destroy an instance or a device hands Boto's out or does nothing, the queue is locked, only what Boto has
 * switched on is there, and a swapchain is a few plain images that go to `video`. */
void SetVulkanHost(const BotoWiiUVulkan& vulkan, const BotoWiiUVideo& video);
