// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <mutex>
#include <vector>

#include "VideoBackends/Vulkan/VulkanLoader.h"
#include "VideoCommon/N64Picture.h"

namespace Vulkan
{
// RT64 draws N64 games on Boto's device and queue.
class VulkanN64Device final : public N64Video::Device
{
public:
  VulkanN64Device();

  const BotoN64Vulkan* GetVulkan() const override;
  void Copy(const BotoN64Picture& picture, AbstractTexture* texture, AbstractTexture* hud) override;

private:
  BotoN64Vulkan m_vulkan{};
  std::vector<const char*> m_extensions;
  // The queue's, while RT64 holds it. Whoever holds the queue may touch it.
  std::mutex* m_locked = nullptr;
};
}  // namespace Vulkan
