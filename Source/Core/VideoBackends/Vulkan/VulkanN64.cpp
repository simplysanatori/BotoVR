// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "VideoBackends/Vulkan/VulkanN64.h"

#include "Common/Assert.h"
#include "VideoBackends/Vulkan/CommandBufferManager.h"
#include "VideoBackends/Vulkan/StateTracker.h"
#include "VideoBackends/Vulkan/VKGfx.h"
#include "VideoBackends/Vulkan/VKTexture.h"
#include "VideoBackends/Vulkan/VulkanContext.h"

namespace Vulkan
{
namespace
{
// RT64 hands its images over in SHADER_READ_ONLY_OPTIMAL and wants them back that way.
void CopyImage(VkImage source, VKTexture* texture, u32 layer)
{
  const VkCommandBuffer command_buffer = g_command_buffer_mgr->GetCurrentCommandBuffer();
  VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  barrier.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
  barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  barrier.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.image = source;
  barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  // It was submitted to this queue before, by RT64: all of that is waited for.
  vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                       VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);

  texture->TransitionToLayout(command_buffer, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
  VkImageCopy copy{};
  copy.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  copy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, layer, 1};
  copy.extent = {texture->GetWidth(), texture->GetHeight(), 1};
  vkCmdCopyImage(command_buffer, source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, texture->GetImage(),
                 VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);

  barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
  barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                       VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
}
}  // namespace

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
    CopyImage(picture.eyes[layer] ? picture.eyes[layer] : picture.eyes[0], target, layer);
  target->FinishedRendering();
  if (picture.hud && hud)
  {
    CopyImage(picture.hud, static_cast<VKTexture*>(hud), 0);
    hud->FinishedRendering();
  }

  // RT64's next use of the images has to come after this one in the queue.
  VKGfx::GetInstance()->ExecuteCommandBuffer(false);
}
}  // namespace Vulkan
