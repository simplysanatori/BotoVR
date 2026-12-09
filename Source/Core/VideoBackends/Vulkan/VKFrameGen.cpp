// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// SPDX-License-Identifier: GPL-3.0-or-later

#ifdef ENABLE_VR

#include "VideoBackends/Vulkan/VKFrameGen.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <vector>

#include "Common/CommonPaths.h"
#include "Common/FileUtil.h"
#include "Common/Logging/Log.h"
#include "VideoBackends/Vulkan/CommandBufferManager.h"
#include "VideoBackends/Vulkan/VKTexture.h"
#include "VideoBackends/Vulkan/VulkanContext.h"
#include "VideoCommon/VR/LSFG/lsfg.h"

namespace Vulkan
{
namespace
{
constexpr int64_t PROBE_AGAIN_NS = 2'000'000'000;
constexpr int64_t LOG_PERIOD_NS = 5'000'000'000;
// The dump waits for the history to settle.
constexpr uint64_t DUMP_AFTER = 1200;

int64_t NowNs()
{
  return std::chrono::duration_cast<std::chrono::nanoseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

VkResult SubmitLocked(VkQueue queue, const VkSubmitInfo* info, VkFence fence, void*)
{
  auto lock = g_command_buffer_mgr->AcquireQueueLock();
  return vkQueueSubmit(queue, 1, info, fence);
}

void Log(int is_error, const char* message, void*)
{
  if (is_error)
    ERROR_LOG_FMT(VIDEO, "Frame Generation: {}", message);
  else
    INFO_LOG_FMT(VIDEO, "Frame Generation: {}", message);
}

uint32_t FindMemory(uint32_t bits, VkMemoryPropertyFlags want)
{
  VkPhysicalDeviceMemoryProperties props = {};
  vkGetPhysicalDeviceMemoryProperties(g_vulkan_context->GetPhysicalDevice(), &props);
  for (uint32_t i = 0; i < props.memoryTypeCount; ++i)
  {
    if ((bits & (1u << i)) && (props.memoryTypes[i].propertyFlags & want) == want)
      return i;
  }
  return UINT32_MAX;
}

void Barrier(VkCommandBuffer cb, VkImage image, VkImageLayout from, VkImageLayout to,
             VkPipelineStageFlags src_stage, VkAccessFlags src_access, VkPipelineStageFlags dst_stage,
             VkAccessFlags dst_access)
{
  VkImageMemoryBarrier barrier = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  barrier.srcAccessMask = src_access;
  barrier.dstAccessMask = dst_access;
  barrier.oldLayout = from;
  barrier.newLayout = to;
  barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.image = image;
  barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  vkCmdPipelineBarrier(cb, src_stage, dst_stage, 0, 0, nullptr, 0, nullptr, 1, &barrier);
}

VkImageCopy WholeImage(uint32_t width, uint32_t height)
{
  VkImageCopy region = {};
  region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.extent = {width, height, 1};
  return region;
}

lsfg_modules* Modules(void* p)
{
  return static_cast<lsfg_modules*>(p);
}
}  // namespace

FrameGenerator::FrameGenerator()
{
  m_modules = new lsfg_modules{};
  if (const char* dir = std::getenv("BOTOVR_FRAME_GEN_DUMP"))
    m_dump_dir = dir;
}

FrameGenerator::~FrameGenerator()
{
  WaitIdle();
  DestroyChains();
  const VkDevice device = g_vulkan_context->GetDevice();
  if (m_queries != VK_NULL_HANDLE)
    vkDestroyQueryPool(device, m_queries, nullptr);
  if (m_dump_buffer != VK_NULL_HANDLE)
    vkDestroyBuffer(device, m_dump_buffer, nullptr);
  if (m_dump_memory != VK_NULL_HANDLE)
    vkFreeMemory(device, m_dump_memory, nullptr);
  lsfg_modules_free(Modules(m_modules));
  delete Modules(m_modules);
}

bool FrameGenerator::CanCopy(VkFormat format)
{
  return format == VK_FORMAT_R8G8B8A8_UNORM || format == VK_FORMAT_R8G8B8A8_SRGB ||
         format == VK_FORMAT_B8G8R8A8_UNORM || format == VK_FORMAT_B8G8R8A8_SRGB;
}

void FrameGenerator::WaitIdle()
{
  auto lock = g_command_buffer_mgr->AcquireQueueLock();
  vkQueueWaitIdle(g_vulkan_context->GetGraphicsQueue());
}

bool FrameGenerator::LoadModules()
{
  if (m_modules_loaded)
    return true;
  const int64_t now = NowNs();
  if (now < m_next_probe_ns)
    return false;
  m_next_probe_ns = now + PROBE_AGAIN_NS;
  const std::string path = VR::FrameGen::FindDll();
  if (path.empty())
  {
    VR::FrameGen::SetState(VR::FrameGen::State::NoDll);
    if (!m_missing_logged)
      WARN_LOG_FMT(VIDEO, "Frame Generation: no Lossless.dll (Import Lossless.dll in Graphics).");
    m_missing_logged = true;
    return false;
  }
  const int status = lsfg_dll_load(path.c_str(), Modules(m_modules));
  if (status != LSFG_OK)
  {
    VR::FrameGen::SetState(VR::FrameGen::State::Error);
    WARN_LOG_FMT(VIDEO, "Frame Generation: {}", lsfg_status_name(status));
    return false;
  }
  // The folder may be the player's home: say only which kind of place it was.
  INFO_LOG_FMT(VIDEO, "Frame Generation: Lossless.dll read ({} shaders, from {}).",
               Modules(m_modules)->n,
               path == VR::FrameGen::ImportedPath(File::GetUserPath(D_USER_IDX)) ?
                   "the user folder" :
                   "Steam");
  m_modules_loaded = true;
  return true;
}

void FrameGenerator::DestroyChains()
{
  const VkDevice device = g_vulkan_context->GetDevice();
  for (Eye& eye : m_eyes)
  {
    if (eye.chain)
      lsfg_chain_free(eye.chain);
    eye.chain = nullptr;
    for (OutImage& out : eye.out)
    {
      if (out.view != VK_NULL_HANDLE)
        vkDestroyImageView(device, out.view, nullptr);
      if (out.image != VK_NULL_HANDLE)
        vkDestroyImage(device, out.image, nullptr);
      if (out.memory != VK_NULL_HANDLE)
        vkFreeMemory(device, out.memory, nullptr);
      out = {};
    }
  }
  m_width = m_height = 0;
  m_count = 0;
}

bool FrameGenerator::Build(uint32_t width, uint32_t height, float flow)
{
  const VkDevice device = g_vulkan_context->GetDevice();
  lsfg_vk_ctx ctx = {};
  ctx.device = device;
  ctx.queue = g_vulkan_context->GetGraphicsQueue();
  ctx.queue_family = g_vulkan_context->GetGraphicsQueueFamilyIndex();
  ctx.ubo_align = std::max<VkDeviceSize>(
      1, g_vulkan_context->GetDeviceInfo().minUniformBufferOffsetAlignment);
  vkGetPhysicalDeviceMemoryProperties(g_vulkan_context->GetPhysicalDevice(), &ctx.mem_props);
  ctx.get_device_proc_addr = vkGetDeviceProcAddr;
  ctx.queue_submit = SubmitLocked;
  ctx.log_msg = Log;

  for (Eye& eye : m_eyes)
  {
    std::array<VkImageView, LSFG_MAX_GENERATIONS> views{};
    for (std::size_t g = 0; g < eye.out.size(); ++g)
    {
      OutImage& out = eye.out[g];
      VkImageCreateInfo info = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
      info.imageType = VK_IMAGE_TYPE_2D;
      info.format = VK_FORMAT_R8G8B8A8_UNORM;
      info.extent = {width, height, 1};
      info.mipLevels = 1;
      info.arrayLayers = 1;
      info.samples = VK_SAMPLE_COUNT_1_BIT;
      info.tiling = VK_IMAGE_TILING_OPTIMAL;
      info.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                   VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
      info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
      info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
      if (vkCreateImage(device, &info, nullptr, &out.image) != VK_SUCCESS)
        return false;
      VkMemoryRequirements req = {};
      vkGetImageMemoryRequirements(device, out.image, &req);
      VkMemoryAllocateInfo alloc = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
      alloc.allocationSize = req.size;
      alloc.memoryTypeIndex = FindMemory(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
      if (alloc.memoryTypeIndex == UINT32_MAX ||
          vkAllocateMemory(device, &alloc, nullptr, &out.memory) != VK_SUCCESS ||
          vkBindImageMemory(device, out.image, out.memory, 0) != VK_SUCCESS)
      {
        return false;
      }
      VkImageViewCreateInfo view = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
      view.image = out.image;
      view.viewType = VK_IMAGE_VIEW_TYPE_2D;
      view.format = VK_FORMAT_R8G8B8A8_UNORM;
      view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
      if (vkCreateImageView(device, &view, nullptr, &out.view) != VK_SUCCESS)
        return false;
      views[g] = out.view;
    }
    eye.chain = lsfg_chain_new(&ctx, Modules(m_modules), VkExtent2D{width, height}, flow,
                               views.data());
    if (!eye.chain)
      return false;
  }
  m_width = width;
  m_height = height;
  m_flow = flow;
  m_count = 0;
  m_pacer.Reset();
  INFO_LOG_FMT(VIDEO, "Frame Generation: ready for {}x{} eyes, flow scale {:.0f}%.", width, height,
               flow * 100.0f);
  return true;
}

bool FrameGenerator::Prepare(uint32_t width, uint32_t height, float flow, VkFormat eye_format)
{
  if (m_failed)
  {
    VR::FrameGen::SetState(VR::FrameGen::State::Error);
    return false;
  }
  if (!g_vulkan_context->SupportsFrameGen() || width < 32 || height < 32 || !CanCopy(eye_format))
    return false;
  if (m_width == width && m_height == height && m_flow == flow && m_eyes[0].chain)
    return true;
  if (!LoadModules())
    return false;
  m_eye_format = eye_format;
  if (m_eyes[0].chain)
    WaitIdle();
  DestroyChains();
  if (!Build(width, height, flow))
  {
    ERROR_LOG_FMT(VIDEO, "Frame Generation: the chain could not be made; it stays off.");
    WaitIdle();
    DestroyChains();
    m_failed = true;
    return false;
  }
  uint32_t families = 0;
  vkGetPhysicalDeviceQueueFamilyProperties(g_vulkan_context->GetPhysicalDevice(), &families,
                                           nullptr);
  std::vector<VkQueueFamilyProperties> family_props(families);
  vkGetPhysicalDeviceQueueFamilyProperties(g_vulkan_context->GetPhysicalDevice(), &families,
                                           family_props.data());
  const uint32_t family = g_vulkan_context->GetGraphicsQueueFamilyIndex();
  if (family < families && family_props[family].timestampValidBits > 0 &&
      m_queries == VK_NULL_HANDLE)
  {
    VkQueryPoolCreateInfo info = {VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    info.queryType = VK_QUERY_TYPE_TIMESTAMP;
    info.queryCount = 2;
    if (vkCreateQueryPool(g_vulkan_context->GetDevice(), &info, nullptr, &m_queries) != VK_SUCCESS)
      m_queries = VK_NULL_HANDLE;
    VkPhysicalDeviceProperties props = {};
    vkGetPhysicalDeviceProperties(g_vulkan_context->GetPhysicalDevice(), &props);
    m_ns_per_tick = props.limits.timestampPeriod;
  }
  return true;
}

int FrameGenerator::Plan(int mode, float display_hz)
{
  const int count = std::clamp(m_pacer.OnGameFrame(NowNs(), mode, display_hz), 0,
                               static_cast<int>(LSFG_MAX_GENERATIONS));
  m_planned = m_count >= 1 ? count : 0;
  return m_planned;
}

void FrameGenerator::Begin(VkCommandBuffer cb)
{
  m_timed = m_queries != VK_NULL_HANDLE;
  if (!m_timed)
    return;
  vkCmdResetQueryPool(cb, m_queries, 0, 2);
  vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, m_queries, 0);
}

void FrameGenerator::Record(VkCommandBuffer cb, uint32_t eye_index, VKTexture* eye_image,
                            int count)
{
  Eye& eye = m_eyes[eye_index];
  if (eye_index == 0)
    m_recorded = count > 0 && m_count >= 1 ? count : 0;
  const VkImage input = lsfg_chain_input(eye.chain, m_count);

  // The game's picture into the chain (its input stays GENERAL).
  const VkImageLayout layout = eye_image->GetLayout();
  eye_image->TransitionToLayout(cb, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
  Barrier(cb, input, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
          VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
          VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
          VK_ACCESS_TRANSFER_WRITE_BIT);
  const VkImageCopy region = WholeImage(m_width, m_height);
  vkCmdCopyImage(cb, eye_image->GetImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, input,
                 VK_IMAGE_LAYOUT_GENERAL, 1, &region);
  eye_image->TransitionToLayout(cb, layout);

  // The optical flow of every frame, then the in-between frames.
  lsfg_chain_shared(eye.chain, cb, m_count);
  if (count <= 0 || m_count < 1)
    return;
  for (int g = 0; g < count; ++g)
  {
    Barrier(cb, eye.out[g].image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT);
  }
  for (int g = 0; g < count; ++g)
  {
    lsfg_chain_generate(eye.chain, cb, m_count, static_cast<std::size_t>(count),
                        static_cast<std::size_t>(g));
  }
  for (int g = 0; g < count; ++g)
  {
    Barrier(cb, eye.out[g].image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
  }

  // The dump: the frame before, the first in-between frame and the game's own.
  if (eye_index == 0 && !m_dump_dir.empty() && !m_dump_recorded && m_count >= DUMP_AFTER &&
      CreateDump())
  {
    VkMemoryBarrier memory = {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    memory.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    memory.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &memory, 0, nullptr, 0, nullptr);
    const VkDeviceSize size = VkDeviceSize{m_width} * m_height * 4;
    VkBufferImageCopy copy = {};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = {m_width, m_height, 1};
    copy.bufferOffset = 0;
    vkCmdCopyImageToBuffer(cb, lsfg_chain_input(eye.chain, m_count - 1), VK_IMAGE_LAYOUT_GENERAL,
                           m_dump_buffer, 1, &copy);
    copy.bufferOffset = size;
    vkCmdCopyImageToBuffer(cb, eye.out[0].image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           m_dump_buffer, 1, &copy);
    copy.bufferOffset = size * 2;
    vkCmdCopyImageToBuffer(cb, input, VK_IMAGE_LAYOUT_GENERAL, m_dump_buffer, 1, &copy);
    m_dump_recorded = true;
    INFO_LOG_FMT(VIDEO, "Frame Generation: dump recorded ({} in-between frames this time).",
                 count);
  }
}

void FrameGenerator::CopyOut(VkCommandBuffer cb, uint32_t eye, int index, VkImage dst)
{
  Barrier(cb, dst, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
          VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT,
          VK_ACCESS_TRANSFER_WRITE_BIT);
  const VkImageCopy region = WholeImage(m_width, m_height);
  vkCmdCopyImage(cb, m_eyes[eye].out[index].image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst,
                 VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
  Barrier(cb, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
          VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
          VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
          VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT);
}

void FrameGenerator::End(VkCommandBuffer cb)
{
  if (m_timed)
    vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, m_queries, 1);
}

void FrameGenerator::Submitted(bool queued)
{
  if (!queued)
  {
    m_count = 0;
    m_timed = false;
    m_dump_recorded = m_dump_done;
    return;
  }
  m_count++;
  m_game_frames++;
  m_generated += static_cast<uint32_t>(m_recorded);
  m_recorded = 0;
}

void FrameGenerator::AfterGpu()
{
  if (m_timed)
  {
    uint64_t ticks[2] = {};
    if (vkGetQueryPoolResults(g_vulkan_context->GetDevice(), m_queries, 0, 2, sizeof(ticks), ticks,
                              sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS &&
        ticks[1] >= ticks[0])
    {
      m_gpu_ms += static_cast<double>(ticks[1] - ticks[0]) * m_ns_per_tick / 1.0e6;
      m_timed_frames++;
    }
    m_timed = false;
  }
  const int64_t now = NowNs();
  if (m_log_start_ns == 0)
    m_log_start_ns = now;
  if (now - m_log_start_ns >= LOG_PERIOD_NS)
  {
    const double seconds = static_cast<double>(now - m_log_start_ns) / 1.0e9;
    INFO_LOG_FMT(VIDEO,
                 "Frame Generation: {:.1f} game frames/s, {:.1f} in-between frames/s, GPU {:.2f} "
                 "ms per game frame for both eyes",
                 m_game_frames / seconds, m_generated / seconds,
                 m_timed_frames ? m_gpu_ms / m_timed_frames : 0.0);
    m_log_start_ns = now;
    m_game_frames = m_generated = m_timed_frames = 0;
    m_gpu_ms = 0.0;
  }

  if (!m_dump_recorded || m_dump_done)
    return;
  m_dump_done = true;
  const std::size_t size = std::size_t{m_width} * m_height * 4;
  void* map = nullptr;
  if (vkMapMemory(g_vulkan_context->GetDevice(), m_dump_memory, 0, size * 3, 0, &map) !=
      VK_SUCCESS)
  {
    return;
  }
  const auto* bytes = static_cast<const uint8_t*>(map);
  const bool bgra =
      m_eye_format == VK_FORMAT_B8G8R8A8_UNORM || m_eye_format == VK_FORMAT_B8G8R8A8_SRGB;
  static constexpr const char* NAMES[3] = {"before", "generated", "game"};
  for (int i = 0; i < 3; ++i)
  {
    std::ofstream file(m_dump_dir + "/frame-gen-" + NAMES[i] + ".ppm", std::ios::binary);
    file << "P6\n" << m_width << ' ' << m_height << "\n255\n";
    const uint8_t* p = bytes + size * i;
    std::vector<char> row(std::size_t{m_width} * 3);
    for (uint32_t y = 0; y < m_height; ++y)
    {
      for (uint32_t x = 0; x < m_width; ++x)
      {
        const uint8_t* px = p + (std::size_t{y} * m_width + x) * 4;
        row[x * 3 + 0] = static_cast<char>(bgra ? px[2] : px[0]);
        row[x * 3 + 1] = static_cast<char>(px[1]);
        row[x * 3 + 2] = static_cast<char>(bgra ? px[0] : px[2]);
      }
      file.write(row.data(), static_cast<std::streamsize>(row.size()));
    }
  }
  // How far apart they are (mean of the absolute differences of R, G and B, 0-255).
  const auto difference = [&](int a, int b) {
    double sum = 0.0;
    for (std::size_t i = 0; i < size; i += 4)
    {
      for (std::size_t c = 0; c < 3; ++c)
        sum += std::abs(int{bytes[size * a + i + c]} - int{bytes[size * b + i + c]});
    }
    return sum / static_cast<double>(size / 4 * 3);
  };
  double brightness = 0.0;
  for (std::size_t i = 0; i < size; i += 4)
    brightness += bytes[size + i] + bytes[size + i + 1] + bytes[size + i + 2];
  brightness /= static_cast<double>(size / 4 * 3);
  INFO_LOG_FMT(VIDEO,
               "Frame Generation: dump written; differences before/generated {:.2f}, "
               "generated/game {:.2f}, before/game {:.2f}; generated brightness {:.1f}",
               difference(0, 1), difference(1, 2), difference(0, 2), brightness);
  vkUnmapMemory(g_vulkan_context->GetDevice(), m_dump_memory);
}

bool FrameGenerator::CreateDump()
{
  if (m_dump_buffer != VK_NULL_HANDLE)
    return true;
  const VkDevice device = g_vulkan_context->GetDevice();
  VkBufferCreateInfo info = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  info.size = VkDeviceSize{m_width} * m_height * 4 * 3;
  info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  if (vkCreateBuffer(device, &info, nullptr, &m_dump_buffer) != VK_SUCCESS)
    return false;
  VkMemoryRequirements req = {};
  vkGetBufferMemoryRequirements(device, m_dump_buffer, &req);
  VkMemoryAllocateInfo alloc = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  alloc.allocationSize = req.size;
  // Cached first: the CPU reads it all back.
  alloc.memoryTypeIndex =
      FindMemory(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                         VK_MEMORY_PROPERTY_HOST_COHERENT_BIT |
                                         VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
  if (alloc.memoryTypeIndex == UINT32_MAX)
  {
    alloc.memoryTypeIndex =
        FindMemory(req.memoryTypeBits,
                   VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
  }
  if (alloc.memoryTypeIndex == UINT32_MAX ||
      vkAllocateMemory(device, &alloc, nullptr, &m_dump_memory) != VK_SUCCESS ||
      vkBindBufferMemory(device, m_dump_buffer, m_dump_memory, 0) != VK_SUCCESS)
  {
    m_dump_dir.clear();
    return false;
  }
  return true;
}
}  // namespace Vulkan

#endif  // ENABLE_VR
