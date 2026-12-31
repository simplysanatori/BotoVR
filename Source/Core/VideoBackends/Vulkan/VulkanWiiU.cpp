// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "VideoBackends/Vulkan/VulkanWiiU.h"

#include <algorithm>

#include "Common/Assert.h"
#include "VideoBackends/Vulkan/CommandBufferManager.h"
#include "VideoBackends/Vulkan/StateTracker.h"
#include "VideoBackends/Vulkan/VKGfx.h"
#include "VideoBackends/Vulkan/VKTexture.h"
#include "VideoBackends/Vulkan/VulkanContext.h"
#include "VideoBackends/Vulkan/VulkanLibraryImage.h"

namespace Vulkan
{
VulkanWiiUDevice::VulkanWiiUDevice()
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
    static_cast<VulkanWiiUDevice*>(user)->m_locked = mutex;
  };
  m_vulkan.unlock_queue = [](void* user) {
    static_cast<VulkanWiiUDevice*>(user)->m_locked->unlock();
  };
  m_vulkan.device_extensions = m_extensions.data();
  m_vulkan.device_extension_count = static_cast<u32>(m_extensions.size());
  m_vulkan.features = g_vulkan_context->GetWiiUFeatures();
}

const BotoWiiUVulkan* VulkanWiiUDevice::GetVulkan() const
{
  return m_vulkan.features ? &m_vulkan : nullptr;
}

u32 VulkanWiiUDevice::GetShadingRateTexelSize() const
{
  return g_vulkan_context->SupportsShadingRateFoveation() ?
             g_vulkan_context->GetShadingRateTexelSize() :
             0;
}

void VulkanWiiUDevice::Copy(const BotoWiiUPicture& picture, AbstractTexture* texture)
{
  ASSERT(picture.format == VK_FORMAT_R8G8B8A8_UNORM);
  DrainRecordingWorkerForDirectAccess();
  // Copies are made outside of a render pass.
  StateTracker::GetInstance()->EndRenderPass();

  auto* const target = static_cast<VKTexture*>(texture);
  for (u32 layer = 0; layer < target->GetLayers(); ++layer)
    CopyLibraryImage(picture.image, target, layer, std::min(layer, picture.layers - 1));
  target->FinishedRendering();
}

void VulkanWiiUDevice::Submit()
{
  // The library's next use of the images has to come after the copies in the queue.
  VKGfx::GetInstance()->ExecuteCommandBuffer(false);
}
}  // namespace Vulkan
