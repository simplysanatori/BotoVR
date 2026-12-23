/* Copyright 2026 Boto VR
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * RT64 on Boto's Vulkan device. RT64 has two threads that draw: "workload" draws the game's frames,
 * once per eye in stereo, and "present" draws the flat picture. Both hand theirs to Boto here. */

/* First: it brings RT64's own Vulkan headers and loader. */
#include "plume_vulkan.h"

#include "video.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "gbi/rt64_f3d.h"
#include "hle/rt64_application.h"
#include "hle/rt64_vr.h"
#include "rhi/rt64_render_hooks.h"

namespace
{
constexpr uint32_t OS_TASK = 0x0FC0;
constexpr uint32_t DP_STATUS_XBUS_DMA = 0x01;
constexpr uint32_t DP_STATUS_FREEZE = 0x02;

/* A picture stays as it is until the third one after it, and the next is drawn before it is handed
 * over: four sets. */
constexpr size_t SETS = 4;
/* The HUD: four pixels each way for one of a 320x240 game's. */
constexpr uint32_t HUD_WIDTH = 1280;
constexpr uint32_t HUD_HEIGHT = 960;

struct Image
{
  std::unique_ptr<RenderTexture> texture;
  std::unique_ptr<RenderFramebuffer> framebuffer;

  void Create(RenderDevice* device, uint32_t width, uint32_t height)
  {
    texture = device->createTexture(
        RenderTextureDesc::ColorTarget(width, height, RenderFormat::R8G8B8A8_UNORM));
    const RenderTexture* attachment = texture.get();
    framebuffer = device->createFramebuffer(RenderFramebufferDesc(&attachment, 1));
  }

  VkImage Get() const
  {
    return texture ? static_cast<plume::VulkanTexture*>(texture.get())->vk : VK_NULL_HANDLE;
  }

  void Barrier(RenderCommandList* list, RenderTextureLayout layout)
  {
    list->barriers(RenderBarrierStage::GRAPHICS, RenderTextureBarrier(texture.get(), layout));
  }
};

/* Images of one size, used in turn. */
template <size_t COUNT>
struct Ring
{
  std::array<std::array<Image, COUNT>, SETS> sets;
  uint32_t width = 0, height = 0;
  size_t next = 0;

  std::array<Image, COUNT>& Current() { return sets[next]; }
  void Advance() { next = (next + 1) % SETS; }
};

class Host final : public RT64::VrHost
{
public:
  explicit Host(const BotoN64Video& video) : m_video(video) {}

  /* Before RT64 starts its threads. */
  void SetDevice(RenderDevice* device) { m_device = device; }

  /* RT64's threads are gone: Boto may still be at the last picture. */
  void Finish() { m_video.picture(m_video.user, nullptr); }

  /* And the queue is idle. */
  void DropImages()
  {
    m_eyes = {};
    m_hud = {};
    m_flat = {};
    m_flat_right = {};
    m_old_eyes.clear();
    m_old_hud.clear();
    m_old_flat.clear();
    m_old_flat_right.clear();
    m_fence.reset();
    m_list.reset();
    m_queue.reset();
  }

  /* Workload thread. */
  RT64::VrFrame beginFrame() override
  {
    RT64::VrFrame frame;
    BotoN64View view = {};
    if (!m_video.begin_frame(m_video.user, &view) || !view.width || !view.height)
      return frame;

    {
      const std::lock_guard lock(m_mutex);
      m_view = view;
      if (!(view.units_per_metre > 0.0f))
        m_view.units_per_metre = 100.0f;
      /* A frame without a camera is a menu or a logo: nothing in it has a place in the world, so it
       * is shown as a picture. The first one after the switch is found out while it is drawn. */
      m_stereo = view.stereo == BOTO_N64_EYES && m_has_camera;
      if (m_stereo)
      {
        Prepare(m_eyes, m_old_eyes, view.width, view.height);
        if (Prepare(m_hud, m_old_hud, HUD_WIDTH, HUD_HEIGHT))
          m_hud_sent = false;
        m_eyes_drawn = 0;
        m_hud_drawn = false;
        frame.mode = RT64::VrFrame::Mode::Stereo;
        frame.eyeWidth = view.width;
        frame.eyeHeight = view.height;
      }
      else
      {
        frame.mode = RT64::VrFrame::Mode::Flat;
        frame.flatHeight = view.height;
        frame.flatPair = view.stereo == BOTO_N64_SCREEN;
      }
    }
    return frame;
  }

  void workloadArrived(const RT64::VrWorkloadInfo& info) override
  {
    const std::lock_guard lock(m_mutex);
    m_has_camera = info.cameraProjections > 0;
    /* The present thread shows this one, from what the left eye's pass draws. */
    m_stereo = m_stereo && m_has_camera;
    /* The games' scales and cameras differ too much for one distance at the screen: close-ups would come
     * far out of it and wide views be flat behind it. Slowly in a scene, at once with a new one. */
    if (info.nearDistance > 0.0f)
    {
      const float change = m_near > 0.0f ? std::log(info.nearDistance / m_near) : 0.0f;
      m_near = m_near > 0.0f && std::fabs(change) < 1.0f ? m_near * std::exp(change * 0.1f) :
                                                           info.nearDistance;
    }
  }

  /* Never between two of the game's frames. */
  void frameWeights(float& cur, float& prev) override { cur = prev = 1.0f; }
  void cameraGroups(uint32_t& primary, uint32_t& secondary) const override
  {
    primary = secondary = 0;
  }

  void eyeCamera(uint32_t eye, const float view[16], const float proj[16], float out_view[16],
                 float out_proj[16]) override
  {
    if (m_view.stereo == BOTO_N64_SCREEN)
    {
      ScreenCamera(eye, view, proj, out_view, out_proj);
      return;
    }

    const BotoN64Eye& e = m_view.eyes[eye];
    const float x = e.rotation[0], y = e.rotation[1], z = e.rotation[2], w = e.rotation[3];
    /* The head's right, up and back, in the game camera's space. */
    const float axes[3][3] = {
        {1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w)},
        {2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w)},
        {2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y)}};
    for (int row = 0; row < 4; row++)
    {
      /* RT64's vectors are rows: each row of the view goes from the camera's space to the eye's. */
      const float* v = view + row * 4;
      float point[3];
      for (int i = 0; i < 3; i++)
        point[i] = v[i] - e.offset[i] * m_view.units_per_metre * v[3];
      for (int i = 0; i < 3; i++)
        out_view[row * 4 + i] =
            point[0] * axes[i][0] + point[1] * axes[i][1] + point[2] * axes[i][2];
      out_view[row * 4 + 3] = v[3];
    }

    std::memcpy(out_proj, proj, sizeof(float) * 16);
    const float width = e.right - e.left, height = e.up - e.down;
    if (!(width > 0.0f) || !(height > 0.0f))
      return;
    /* The depth terms are the game's. proj[11] is what z adds to w, -1 for most games. */
    const float depth = std::fabs(proj[11]) > 0.0f ? proj[11] : -1.0f;
    out_proj[0] = std::copysign(2.0f * std::fabs(depth) / width, proj[0]);
    out_proj[5] = std::copysign(2.0f * std::fabs(depth) / height, proj[5]);
    out_proj[8] = -depth * (e.right + e.left) / width;
    out_proj[9] = -depth * (e.up + e.down) / height;
  }

  RenderFramebuffer* eyeFramebuffer(uint32_t eye, uint32_t* width, uint32_t* height) override
  {
    *width = m_eyes.width;
    *height = m_eyes.height;
    return m_eyes.Current()[eye].framebuffer.get();
  }

  void beginEye(uint32_t eye, RenderCommandList* list) override
  {
    m_eyes.Current()[eye].Barrier(list, RenderTextureLayout::COLOR_WRITE);
  }

  void recordEye(uint32_t eye, RenderCommandList* list, RenderTexture*, uint32_t, uint32_t,
                 bool drawn) override
  {
    if (!drawn)
      return;
    m_eyes.Current()[eye].Barrier(list, RenderTextureLayout::SHADER_READ);
    m_eyes_drawn |= 1u << eye;
  }

  void eyeDone(uint32_t, const RT64::VrEyeStats&) override {}
  uint32_t hiddenMesh(uint32_t, const float**) override { return 0; }
  bool wantPlayerExtent(float*, float&) override { return false; }
  void playerExtent(float, float, uint32_t) override {}

  RenderFramebuffer* hudAcquire(uint32_t calls, uint64_t signature, uint32_t* width,
                                uint32_t* height) override
  {
    const std::lock_guard lock(m_mutex);
    m_hud_visible = calls > 0;
    if (!m_hud_visible || (m_hud_sent && signature == m_hud_signature))
      return nullptr;
    m_hud_signature = signature;
    *width = m_hud.width;
    *height = m_hud.height;
    return m_hud.Current()[0].framebuffer.get();
  }

  void beginHud(RenderCommandList* list) override
  {
    m_hud.Current()[0].Barrier(list, RenderTextureLayout::COLOR_WRITE);
  }

  void endHud(RenderCommandList* list) override
  {
    m_hud.Current()[0].Barrier(list, RenderTextureLayout::SHADER_READ);
    m_hud_drawn = true;
  }

  void hudRecorded(double, double) override {}

  void endFrame() override
  {
    const std::lock_guard lock(m_mutex);
    if (!m_stereo || m_eyes_drawn != 3)
      return;

    BotoN64Picture picture = {};
    picture.cookie = m_view.cookie;
    picture.width = m_eyes.width;
    picture.height = m_eyes.height;
    picture.format = VK_FORMAT_R8G8B8A8_UNORM;
    picture.stereo = BOTO_N64_EYES;
    picture.eyes[0] = m_eyes.Current()[0].Get();
    picture.eyes[1] = m_eyes.Current()[1].Get();
    if (m_hud_drawn)
    {
      picture.hud = m_hud.Current()[0].Get();
      picture.hud_width = m_hud.width;
      picture.hud_height = m_hud.height;
      m_hud_sent = true;
      m_hud.Advance();
    }
    picture.hud_visible = m_hud_visible;
    m_eyes.Advance();
    Send(picture);
  }

  /* Present thread. */
  RenderFramebuffer* panelAcquire(RenderTexture** texture, uint32_t* width,
                                  uint32_t* height) override
  {
    std::unique_lock lock(m_mutex);
    if (m_stereo || !m_view.height)
      return nullptr;

    /* In stereo the size is an eye's; the picture is still the console's 4:3. */
    m_flat_cookie = m_view.cookie;
    m_right_drawn = false;
    Prepare(m_flat, m_old_flat,
            m_view.stereo == BOTO_N64_EYES ? m_view.height * 4 / 3 : m_view.width, m_view.height);
    Image& image = m_flat.Current()[0];
    lock.unlock();

    *texture = image.texture.get();
    *width = m_flat.width;
    *height = m_flat.height;
    Submit([&](RenderCommandList* list) { image.Barrier(list, RenderTextureLayout::COLOR_WRITE); });
    return image.framebuffer.get();
  }

  RenderFramebuffer* panelRightEye(RenderTexture** texture) override
  {
    std::unique_lock lock(m_mutex);
    Prepare(m_flat_right, m_old_flat_right, m_flat.width, m_flat.height);
    Image& image = m_flat_right.Current()[0];
    lock.unlock();

    *texture = image.texture.get();
    Submit([&](RenderCommandList* list) { image.Barrier(list, RenderTextureLayout::COLOR_WRITE); });
    m_right_drawn = true;
    return image.framebuffer.get();
  }

  void panelRelease() override
  {
    Image& image = m_flat.Current()[0];
    Submit([&](RenderCommandList* list) {
      image.Barrier(list, RenderTextureLayout::SHADER_READ);
      if (m_right_drawn)
        m_flat_right.Current()[0].Barrier(list, RenderTextureLayout::SHADER_READ);
    });

    const std::lock_guard lock(m_mutex);
    /* The other thread has gone over to the eyes since. */
    if (m_stereo)
      return;
    BotoN64Picture picture = {};
    picture.cookie = m_flat_cookie;
    picture.width = m_flat.width;
    picture.height = m_flat.height;
    picture.format = VK_FORMAT_R8G8B8A8_UNORM;
    picture.eyes[0] = image.Get();
    m_flat.Advance();
    if (m_right_drawn)
    {
      picture.stereo = BOTO_N64_SCREEN;
      picture.eyes[1] = m_flat_right.Current()[0].Get();
      m_flat_right.Advance();
    }
    m_hud_sent = m_hud_visible = false;
    Send(picture);
  }

  void threadExit() override {}

private:
  /* One eye of a screen with depth. In the picture a point moves by shift * (1 - distance / depth),
   * which is an eye that far to the side with its frustum sheared so that both meet at the distance.
   * All in the projection: what the game derives from its camera's place stays as it is. */
  void ScreenCamera(uint32_t eye, const float view[16], const float proj[16], float out_view[16],
                    float out_proj[16]) const
  {
    std::memcpy(out_view, view, sizeof(float) * 16);
    std::memcpy(out_proj, proj, sizeof(float) * 16);
    const float shift = m_view.screen_shift[eye];
    for (int row = 0; row < 4; row++)
      out_proj[row * 4] += shift * proj[row * 4 + 3];
    /* Some games scale the whole matrix, and w with it: proj[11] says by how much. */
    out_proj[12] -= shift * m_view.screen_distance * m_near * std::fabs(proj[11]);
  }

  template <size_t COUNT>
  struct Retired
  {
    uint64_t picture;
    Ring<COUNT> ring;
  };

  template <size_t COUNT>
  bool Prepare(Ring<COUNT>& ring, std::vector<Retired<COUNT>>& old, uint32_t width, uint32_t height)
  {
    /* Boto is done with a picture at the third after it, and the GPU with Boto's use of it by the
     * time RT64 has waited for a frame drawn since. */
    std::erase_if(old, [&](const Retired<COUNT>& r) { return m_pictures > r.picture + 2 * SETS; });
    if (ring.width == width && ring.height == height)
      return false;
    if (ring.width)
      old.push_back({m_pictures, std::move(ring)});
    ring = {};
    ring.width = width;
    ring.height = height;
    for (auto& set : ring.sets)
    {
      for (Image& image : set)
        image.Create(m_device, width, height);
    }
    return true;
  }

  /* RT64 has no command list of its own open around the flat picture. */
  template <typename F>
  void Submit(F&& record)
  {
    if (!m_queue)
    {
      m_queue = m_device->createCommandQueue(RenderCommandListType::DIRECT);
      m_list = m_queue->createCommandList();
      m_fence = m_device->createCommandFence();
    }
    m_list->begin();
    record(m_list.get());
    m_list->end();
    m_queue->executeCommandLists(m_list.get(), m_fence.get());
    m_queue->waitForCommandFence(m_fence.get());
  }

  void Send(const BotoN64Picture& picture)
  {
    m_pictures++;
    m_video.picture(m_video.user, &picture);
  }

  const BotoN64Video m_video;
  RenderDevice* m_device = nullptr;

  /* The view, the choice between the two threads and the pictures' order. */
  std::mutex m_mutex;
  BotoN64View m_view = {};
  bool m_stereo = false;
  bool m_has_camera = false;
  float m_near = 0.0f; /* the nearest things' distance, eased; workload thread only */
  uint64_t m_pictures = 0;

  Ring<2> m_eyes;
  std::vector<Retired<2>> m_old_eyes;
  uint32_t m_eyes_drawn = 0;

  Ring<1> m_hud;
  std::vector<Retired<1>> m_old_hud;
  bool m_hud_drawn = false, m_hud_sent = false, m_hud_visible = false;
  uint64_t m_hud_signature = 0;

  Ring<1> m_flat;
  std::vector<Retired<1>> m_old_flat;
  uint64_t m_flat_cookie = 0;
  Ring<1> m_flat_right;
  std::vector<Retired<1>> m_old_flat_right;
  bool m_right_drawn = false; /* present thread only */

  /* Present thread only. */
  std::unique_ptr<RenderCommandQueue> m_queue;
  std::unique_ptr<RenderCommandList> m_list;
  std::unique_ptr<RenderCommandFence> m_fence;
};

BotoN64Vulkan s_vulkan;
std::unique_ptr<Host> s_host;
std::unique_ptr<RT64::Application> s_app;
const char* s_error;

template <typename T>
const T* FindFeatures(const VkPhysicalDeviceFeatures2* features, VkStructureType type)
{
  const auto* next =
      features ? static_cast<const VkBaseInStructure*>(features->pNext) : nullptr;
  while (next && next->sType != type)
    next = next->pNext;
  return reinterpret_cast<const T*>(next);
}

/* What RT64's shaders and pipelines can't do without, or null. */
const char* FindMissingFeature(const BotoN64Vulkan& vulkan)
{
  const auto* v12 = FindFeatures<VkPhysicalDeviceVulkan12Features>(
      vulkan.features, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES);
  const auto* indexing = FindFeatures<VkPhysicalDeviceDescriptorIndexingFeatures>(
      vulkan.features, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_FEATURES);
  const auto* layout = FindFeatures<VkPhysicalDeviceScalarBlockLayoutFeatures>(
      vulkan.features, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SCALAR_BLOCK_LAYOUT_FEATURES);
  const auto indexing_on = [](const auto* f) {
    return f && f->shaderSampledImageArrayNonUniformIndexing &&
           f->descriptorBindingSampledImageUpdateAfterBind && f->descriptorBindingPartiallyBound &&
           f->descriptorBindingVariableDescriptorCount && f->runtimeDescriptorArray;
  };
  if (!vulkan.features)
    return "any feature";
  if (!indexing_on(v12) && !indexing_on(indexing))
    return "descriptor indexing";
  if (!(v12 && v12->scalarBlockLayout) && !(layout && layout->scalarBlockLayout))
    return "scalarBlockLayout";
  if (!vulkan.features->features.shaderClipDistance)
    return "shaderClipDistance";
  if (!vulkan.features->features.depthClamp)
    return "depthClamp";
  if (!vulkan.features->features.dualSrcBlend)
    return "dualSrcBlend";

  const bool mirror_clamp =
      (v12 && v12->samplerMirrorClampToEdge) ||
      std::any_of(vulkan.device_extensions,
                  vulkan.device_extensions + vulkan.device_extension_count, [](const char* name) {
                    return !std::strcmp(name, VK_KHR_SAMPLER_MIRROR_CLAMP_TO_EDGE_EXTENSION_NAME);
                  });
  if (!mirror_clamp)
    return VK_KHR_SAMPLER_MIRROR_CLAMP_TO_EDGE_EXTENSION_NAME;

#ifdef BOTO_N64_WAVE_OPS
  const auto get_properties = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties2>(
      vulkan.get_instance_proc_addr(vulkan.instance, "vkGetPhysicalDeviceProperties2"));
  if (!get_properties)
    return "Vulkan 1.1";
  VkPhysicalDeviceSubgroupProperties subgroup = {
      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES};
  VkPhysicalDeviceProperties2 properties = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
                                            &subgroup};
  get_properties(vulkan.physical_device, &properties);
  constexpr VkSubgroupFeatureFlags operations =
      VK_SUBGROUP_FEATURE_VOTE_BIT | VK_SUBGROUP_FEATURE_BALLOT_BIT;
  if (!(subgroup.supportedStages & VK_SHADER_STAGE_FRAGMENT_BIT) ||
      (subgroup.supportedOperations & operations) != operations)
  {
    return "subgroup vote and ballot in fragment shaders";
  }
#endif
  return nullptr;
}

void DeviceReady(RenderInterface*, RenderDevice* device)
{
  s_host->SetDevice(device);
}

/* RT64 has stopped its threads and is about to free what they used. */
void ThreadsGone()
{
  s_host->Finish();
  const auto wait_idle = reinterpret_cast<PFN_vkQueueWaitIdle>(
      s_vulkan.get_instance_proc_addr(s_vulkan.instance, "vkQueueWaitIdle"));
  s_vulkan.lock_queue(s_vulkan.user);
  wait_idle(s_vulkan.queue);
  s_vulkan.unlock_queue(s_vulkan.user);
  s_host->DropImages();
}

void CheckMicrocode()
{
  if (s_app->interpreter->unsupportedUCode())
    s_error = "This game draws in a way that isn't supported yet.";
}
}  // namespace

int boto_video_open(const BotoN64Vulkan* vulkan, const BotoN64Video* video, GFX_INFO info,
                    void (*log)(int level, const char* text), char* error, size_t error_size)
{
  boto_video_close();
  s_vulkan = *vulkan;

  const auto fail = [&](const char* text) {
    std::snprintf(error, error_size, "%s", text);
    boto_video_close();
    return 0;
  };

  if (const char* missing = FindMissingFeature(*vulkan))
  {
    const std::string text = std::string("RT64 needs this from the graphics driver: ") + missing;
    log(1, text.c_str());
    return fail("This graphics card or its driver can't run N64 games.");
  }

  plume::VulkanHostDevice device;
  device.getInstanceProcAddr = vulkan->get_instance_proc_addr;
  device.instance = vulkan->instance;
  device.physicalDevice = vulkan->physical_device;
  device.device = vulkan->device;
  device.queueFamily = vulkan->queue_family;
  device.queue = vulkan->queue;
  device.user = vulkan->user;
  device.lockQueue = vulkan->lock_queue;
  device.unlockQueue = vulkan->unlock_queue;
  device.extensions.insert(vulkan->device_extensions,
                           vulkan->device_extensions + vulkan->device_extension_count);
  device.features = vulkan->features;
  plume::SetVulkanHostDevice(&device);

  RT64::Application::Core core = {};
  core.HEADER = info.HEADER;
  core.RDRAM = info.RDRAM;
  core.DMEM = info.DMEM;
  core.IMEM = info.IMEM;
  core.MI_INTR_REG = info.MI_INTR_REG;
  core.DPC_START_REG = info.DPC_START_REG;
  core.DPC_END_REG = info.DPC_END_REG;
  core.DPC_CURRENT_REG = info.DPC_CURRENT_REG;
  core.DPC_STATUS_REG = info.DPC_STATUS_REG;
  core.DPC_CLOCK_REG = info.DPC_CLOCK_REG;
  core.DPC_BUFBUSY_REG = info.DPC_BUFBUSY_REG;
  core.DPC_PIPEBUSY_REG = info.DPC_PIPEBUSY_REG;
  core.DPC_TMEM_REG = info.DPC_TMEM_REG;
  core.VI_STATUS_REG = info.VI_STATUS_REG;
  core.VI_ORIGIN_REG = info.VI_ORIGIN_REG;
  core.VI_WIDTH_REG = info.VI_WIDTH_REG;
  core.VI_INTR_REG = info.VI_INTR_REG;
  core.VI_V_CURRENT_LINE_REG = info.VI_V_CURRENT_LINE_REG;
  core.VI_TIMING_REG = info.VI_TIMING_REG;
  core.VI_V_SYNC_REG = info.VI_V_SYNC_REG;
  core.VI_H_SYNC_REG = info.VI_H_SYNC_REG;
  core.VI_LEAP_REG = info.VI_LEAP_REG;
  core.VI_H_START_REG = info.VI_H_START_REG;
  core.VI_V_START_REG = info.VI_V_START_REG;
  core.VI_V_BURST_REG = info.VI_V_BURST_REG;
  core.VI_X_SCALE_REG = info.VI_X_SCALE_REG;
  core.VI_Y_SCALE_REG = info.VI_Y_SCALE_REG;
  core.checkInterrupts = info.CheckInterrupts;

  RT64::ApplicationConfiguration config;
  config.detectDataPath = false;
  config.useConfigurationFile = false;
  config.externalWindow = true;
  config.withoutSwapChain = true;

  s_host = std::make_unique<Host>(*video);
  RT64::SetVrHost(s_host.get());
  RT64::SetRenderHooks(&DeviceReady, nullptr, &ThreadsGone);
  s_app = std::make_unique<RT64::Application>(core, config);
  s_app->userConfig.graphicsAPI = RT64::UserConfiguration::GraphicsAPI::Vulkan;
  if (s_app->setup(0) != RT64::Application::SetupResult::Success)
    return fail("The N64's graphics couldn't be started.");
  return 1;
}

void boto_video_dlist(void)
{
  if (!s_app || s_error)
    return;
  const auto& core = s_app->core;
  const auto* task = reinterpret_cast<const OSTask_t*>(core.DMEM + OS_TASK);
  s_app->state->rsp->reset();
  s_app->interpreter->loadUCodeGBI(task->ucode, task->ucode_data, true);
  CheckMicrocode();
  if (s_error)
    return;
  s_app->processDisplayLists(core.RDRAM, task->data_ptr, 0, true);
  CheckMicrocode();
}

void boto_video_rdplist(void)
{
  if (!s_app || s_error)
    return;
  const auto& core = s_app->core;
  uint8_t* memory = (*core.DPC_STATUS_REG & DP_STATUS_XBUS_DMA) ? core.DMEM : core.RDRAM;
  *core.DPC_STATUS_REG &= ~DP_STATUS_FREEZE;
  s_app->processDisplayLists(memory, *core.DPC_CURRENT_REG, *core.DPC_END_REG, false);
  *core.DPC_START_REG = *core.DPC_CURRENT_REG = *core.DPC_END_REG;
}

void boto_video_vi(void)
{
  if (s_app && !s_error)
    s_app->updateScreen();
}

void boto_video_state_loaded(void)
{
  /* RT64 compares the framebuffers it keeps with the memory before it uses them. The microcode it
   * knows by its address only. */
  if (s_app)
    s_app->interpreter->UCode = {};
}

const char* boto_video_error(void)
{
  return s_error;
}

void boto_video_close(void)
{
  if (s_app)
  {
    s_app->end();
    s_app.reset();
  }
  RT64::SetRenderHooks(nullptr, nullptr, nullptr);
  RT64::SetVrHost(nullptr);
  s_host.reset();
  plume::SetVulkanHostDevice(nullptr);
  s_vulkan = {};
  s_error = nullptr;
}
