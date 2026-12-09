// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// SPDX-License-Identifier: GPL-3.0-or-later

// Frame Generation's GPU side (VideoCommon/VR/FrameGen.h has the rest), from Azahar VR's
// frame_xr/vis/frame_gen.cpp. Video thread only: VulkanOpenXR records it into the command buffer
// of a Stereoscopic 3D pair, after the eye blits and before the pair's one submit.

#pragma once

#ifdef ENABLE_VR

#include <array>
#include <cstdint>
#include <string>

#include "VideoBackends/Vulkan/VulkanLoader.h"
#include "VideoCommon/VR/FrameGen.h"

struct lsfg_chain;

namespace Vulkan
{
class VKTexture;

class FrameGenerator
{
public:
  FrameGenerator();
  // Waits for the graphics queue to be idle.
  ~FrameGenerator();

  FrameGenerator(const FrameGenerator&) = delete;
  FrameGenerator& operator=(const FrameGenerator&) = delete;

  // Outside the handoff: the chains for eye images of this size and flow scale, built when needed
  // (a submit and a wait of their own). False: no in-between frames now.
  bool Prepare(uint32_t width, uint32_t height, float flow, VkFormat eye_format);

  // How many in-between frames come with this game frame (none without a frame before it).
  int Plan(int mode, float display_hz);

  // Records each eye: the game's picture into the chain, then `count` in-between frames.
  void Begin(VkCommandBuffer cb);
  void Record(VkCommandBuffer cb, uint32_t eye, VKTexture* eye_image, int count);
  // In-between frame `index` of `eye` into a swapchain image, left COLOR_ATTACHMENT_OPTIMAL.
  void CopyOut(VkCommandBuffer cb, uint32_t eye, int index, VkImage dst);
  void End(VkCommandBuffer cb);

  // The submit is queued (the chains' history moves on), or it failed (it starts again).
  void Submitted(bool queued);
  // After the GPU finished the pair: its timings, and the dump when one was asked for.
  void AfterGpu();

  int64_t GetInterval() const { return m_pacer.interval_ns; }

  // 8-bit RGBA or BGRA, the formats copied as they are.
  static bool CanCopy(VkFormat format);

private:
  struct OutImage
  {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
  };
  struct Eye
  {
    lsfg_chain* chain = nullptr;
    std::array<OutImage, VR::FrameGen::MAX_GENERATIONS> out{};
  };

  bool LoadModules();
  bool Build(uint32_t width, uint32_t height, float flow);
  void DestroyChains();
  void WaitIdle();
  bool CreateDump();

  std::array<Eye, 2> m_eyes{};
  uint32_t m_width = 0;
  uint32_t m_height = 0;
  float m_flow = 0.0f;
  VkFormat m_eye_format = VK_FORMAT_UNDEFINED;
  bool m_failed = false;
  uint64_t m_count = 0;
  VR::FrameGen::Pacer m_pacer;
  int m_planned = 0;
  int m_recorded = 0;  // in-between frames recorded this pair

  void* m_modules = nullptr;  // lsfg_modules
  bool m_modules_loaded = false;
  int64_t m_next_probe_ns = 0;
  bool m_missing_logged = false;

  // GPU time of the generation, and what was made, per log period.
  VkQueryPool m_queries = VK_NULL_HANDLE;
  double m_ns_per_tick = 0.0;
  bool m_timed = false;
  double m_gpu_ms = 0.0;
  uint32_t m_timed_frames = 0;
  uint32_t m_game_frames = 0;
  uint32_t m_generated = 0;
  int64_t m_log_start_ns = 0;

  // BOTOVR_FRAME_GEN_DUMP=<folder>: eye 0's frame before, an in-between frame and the game's own
  // frame, once, as PPM files there (for desktop checks).
  std::string m_dump_dir;
  bool m_dump_recorded = false;
  bool m_dump_done = false;
  VkBuffer m_dump_buffer = VK_NULL_HANDLE;
  VkDeviceMemory m_dump_memory = VK_NULL_HANDLE;
};
}  // namespace Vulkan

#endif  // ENABLE_VR
