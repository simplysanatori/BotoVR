// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <mutex>
#include <vector>

#include "VideoBackends/Vulkan/VulkanLoader.h"
#include "VideoCommon/WiiUPicture.h"

namespace Vulkan
{
// Cemu draws Wii U games on Boto's device and queue.
class VulkanWiiUDevice final : public WiiUVideo::Device
{
public:
  VulkanWiiUDevice();

  const BotoWiiUVulkan* GetVulkan() const override;
  u32 GetShadingRateTexelSize() const override;
  void Copy(const BotoWiiUPicture& picture, AbstractTexture* texture) override;
  void Submit() override;

private:
  BotoWiiUVulkan m_vulkan{};
  std::vector<const char*> m_extensions;
  // The queue's, while Cemu holds it. Whoever holds the queue may touch it.
  std::mutex* m_locked = nullptr;
};
}  // namespace Vulkan
