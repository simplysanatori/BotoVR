// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "VideoBackends/Vulkan/VulkanN64.h"

#include "Common/Assert.h"
#include "VideoBackends/Vulkan/CommandBufferManager.h"
#include "VideoBackends/Vulkan/StateTracker.h"
#include "VideoBackends/Vulkan/VKGfx.h"
#include "VideoBackends/Vulkan/VKTexture.h"
#include "VideoBackends/Vulkan/VulkanContext.h"
#include "VideoBackends/Vulkan/VulkanLibraryImage.h"

namespace Vulkan
{
VulkanN64Device::VulkanN64Device()
{
  for (const std::string& name : g_vulkan_context->GetDeviceExtensions())
    m_extensions.push_back(name.c_str());

  m_vulkan.get_instance_proc_addr = vkGetInstanceProcAddr;
  m_vulkan.instance = g_vulkan_context->GetVulkanInstance();
  m_vulkan.physical_device = g_vulkan_context->GetPhysicalDevice();
  m_vulkan.device = g_vulkan_context->GetDevice();
  m_vulkan.queue_family = g_vulkan_context->GetGraphicsQueueFamilyIndex();
  m_vulkan.queue = g_vulkan_context->GetGraphicsQueue();
  m_vulkan.user = this;
  m_vulkan.lock_queue = [](void* user) {
    std::mutex* const mutex = g_command_buffer_mgr->AcquireQueueLock().release();
    static_cast<VulkanN64Device*>(user)->m_locked = mutex;
  };
  m_vulkan.unlock_queue = [](void* user) {
    static_cast<VulkanN64Device*>(user)->m_locked->unlock();
  };
  m_vulkan.device_extensions = m_extensions.data();
  m_vulkan.device_extension_count = static_cast<u32>(m_extensions.size());
  m_vulkan.features = g_vulkan_context->GetN64Features();
}

const BotoN64Vulkan* VulkanN64Device::GetVulkan() const
{
  return m_vulkan.features ? &m_vulkan : nullptr;
}

void VulkanN64Device::Copy(const BotoN64Picture& picture, AbstractTexture* texture,
                           AbstractTexture* hud)
{
  ASSERT(picture.format == VK_FORMAT_R8G8B8A8_UNORM);
  DrainRecordingWorkerForDirectAccess();
  // Copies are made outside of a render pass.
  StateTracker::GetInstance()->EndRenderPass();

  auto* const target = static_cast<VKTexture*>(texture);
  for (u32 layer = 0; layer < target->GetLayers(); ++layer)
    CopyLibraryImage(picture.eyes[layer] ? picture.eyes[layer] : picture.eyes[0], target, layer);
  target->FinishedRendering();
  if (picture.hud && hud)
  {
    CopyLibraryImage(picture.hud, static_cast<VKTexture*>(hud), 0);
    hud->FinishedRendering();
  }

  // RT64's next use of the images has to come after this one in the queue.
  VKGfx::GetInstance()->ExecuteCommandBuffer(false);
}
}  // namespace Vulkan
