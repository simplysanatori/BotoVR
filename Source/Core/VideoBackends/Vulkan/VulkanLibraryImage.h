// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "Common/CommonTypes.h"
#include "VideoBackends/Vulkan/VulkanLoader.h"

namespace Vulkan
{
class VKTexture;

// Video thread, outside of a render pass. A picture of a game that runs in a library of its own (N64,
// Wii U) into a layer of Boto's texture of the same size. The library hands its images over in
// SHADER_READ_ONLY_OPTIMAL and wants them back that way.
void CopyLibraryImage(VkImage source, VKTexture* texture, u32 layer, u32 source_layer = 0);
}  // namespace Vulkan
