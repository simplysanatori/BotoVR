/* Copyright 2026 Boto VR
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "test_vulkan.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <vector>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#include "stb_image_write.h"

namespace
{
/* What RT64 can use, as far as the GPU has it. */
constexpr const char* EXTENSIONS[] = {
    VK_EXT_DESCRIPTOR_INDEXING_EXTENSION_NAME, VK_EXT_SCALAR_BLOCK_LAYOUT_EXTENSION_NAME,
    VK_KHR_SAMPLER_MIRROR_CLAMP_TO_EDGE_EXTENSION_NAME, VK_EXT_LOAD_STORE_OP_NONE_EXTENSION_NAME};

/* EYE_SIZE=N in the environment: the headset's size, for speed. */
uint32_t EyeSize()
{
  static const char* const size = std::getenv("EYE_SIZE");
  return size ? uint32_t(std::atoi(size)) : 1200;
}

class Impl final : public TestVulkan
{
public:
  Impl(int stereo, const float head[4]) : m_stereo(stereo) { std::copy_n(head, 4, m_head); }

  ~Impl() override
  {
    if (m_device)
    {
      Get<PFN_vkDeviceWaitIdle>("vkDeviceWaitIdle")(m_device);
      Get<PFN_vkDestroyCommandPool>("vkDestroyCommandPool")(m_device, m_pool, nullptr);
      Get<PFN_vkDestroyDevice>("vkDestroyDevice")(m_device, nullptr);
    }
    if (m_instance)
      Get<PFN_vkDestroyInstance>("vkDestroyInstance")(m_instance, nullptr);
  }

  bool Open()
  {
#if defined(_WIN32)
    const HMODULE loader = LoadLibraryW(L"vulkan-1.dll");
    const auto dlsym = [](HMODULE library, const char* name) {
      return reinterpret_cast<void*>(GetProcAddress(library, name));
    };
#elif defined(__ANDROID__)
    void* const loader = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
#else
    void* const loader = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
#endif
    if (!loader)
      return false;
    m_vulkan.get_instance_proc_addr =
        reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(loader, "vkGetInstanceProcAddr"));

    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.apiVersion = VK_API_VERSION_1_1; /* Boto VR's */
    VkInstanceCreateInfo instance{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    instance.pApplicationInfo = &app;
    if (Get<PFN_vkCreateInstance>("vkCreateInstance")(&instance, nullptr, &m_instance) != VK_SUCCESS)
      return false;

    uint32_t count = 1;
    Get<PFN_vkEnumeratePhysicalDevices>("vkEnumeratePhysicalDevices")(m_instance, &count, &m_gpu);
    if (!m_gpu)
      return false;
    VkPhysicalDeviceProperties properties;
    Get<PFN_vkGetPhysicalDeviceProperties>("vkGetPhysicalDeviceProperties")(m_gpu, &properties);
    std::fprintf(stderr, "  %s\n", properties.deviceName);

    const auto families = Get<PFN_vkGetPhysicalDeviceQueueFamilyProperties>(
        "vkGetPhysicalDeviceQueueFamilyProperties");
    families(m_gpu, &count, nullptr);
    std::vector<VkQueueFamilyProperties> family(count);
    families(m_gpu, &count, family.data());
    constexpr VkQueueFlags wanted = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;
    while (m_family < count && (family[m_family].queueFlags & wanted) != wanted)
      ++m_family;
    if (m_family == count)
      return false;

    const auto extensions =
        Get<PFN_vkEnumerateDeviceExtensionProperties>("vkEnumerateDeviceExtensionProperties");
    extensions(m_gpu, nullptr, &count, nullptr);
    std::vector<VkExtensionProperties> extension(count);
    extensions(m_gpu, nullptr, &count, extension.data());
    for (const char* name : EXTENSIONS)
      if (std::any_of(extension.begin(), extension.end(), [&](const VkExtensionProperties& e) {
            return std::strcmp(e.extensionName, name) == 0;
          }))
        m_extensions.push_back(name);

    m_features = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &m_indexing};
    m_indexing = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_FEATURES, &m_layout};
    m_layout = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SCALAR_BLOCK_LAYOUT_FEATURES, &m_robustness};
    m_robustness = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_EXT};
    Get<PFN_vkGetPhysicalDeviceFeatures2>("vkGetPhysicalDeviceFeatures2")(m_gpu, &m_features);
    PrintLimits();
    UseBotosFeatures();

    const float priority = 1.0f;
    VkDeviceQueueCreateInfo queue{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    queue.queueFamilyIndex = m_family;
    queue.queueCount = 1;
    queue.pQueuePriorities = &priority;
    VkDeviceCreateInfo device{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &m_features};
    device.queueCreateInfoCount = 1;
    device.pQueueCreateInfos = &queue;
    device.enabledExtensionCount = uint32_t(m_extensions.size());
    device.ppEnabledExtensionNames = m_extensions.data();
    if (Get<PFN_vkCreateDevice>("vkCreateDevice")(m_gpu, &device, nullptr, &m_device) != VK_SUCCESS)
      return false;
    Get<PFN_vkGetDeviceQueue>("vkGetDeviceQueue")(m_device, m_family, 0, &m_queue);

    VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pool.queueFamilyIndex = m_family;
    Get<PFN_vkCreateCommandPool>("vkCreateCommandPool")(m_device, &pool, nullptr, &m_pool);

    m_vulkan.instance = m_instance;
    m_vulkan.physical_device = m_gpu;
    m_vulkan.device = m_device;
    m_vulkan.queue_family = m_family;
    m_vulkan.queue = m_queue;
    m_vulkan.user = this;
    m_vulkan.lock_queue = [](void* user) { static_cast<Impl*>(user)->m_queue_lock.lock(); };
    m_vulkan.unlock_queue = [](void* user) { static_cast<Impl*>(user)->m_queue_lock.unlock(); };
    m_vulkan.device_extensions = m_extensions.data();
    m_vulkan.device_extension_count = uint32_t(m_extensions.size());
    m_vulkan.features = &m_features;

    m_video.user = this;
    m_video.begin_frame = [](void* user, BotoN64View* view) {
      static_cast<Impl*>(user)->BeginFrame(view);
      return 1;
    };
    m_video.picture = [](void* user, const BotoN64Picture* picture) {
      Impl* const impl = static_cast<Impl*>(user);
      if (picture)
        impl->Picture(*picture);
      else
        impl->Forget(); /* the images go; nothing here is using them */
    };
    return true;
  }

  const BotoN64Vulkan* Vulkan() const override { return &m_vulkan; }
  const BotoN64Video* Video() const override { return &m_video; }

  void Forget()
  {
    std::lock_guard guard(m_lock);
    m_hud = VK_NULL_HANDLE;
  }
  void Start() override
  {
    std::lock_guard guard(m_lock);
    m_keep.clear();
    m_pictures = 0;
  }
  void Keep(const std::string& path) override
  {
    std::lock_guard guard(m_lock);
    m_keep = path;
  }
  int Pictures() const override
  {
    std::lock_guard guard(m_lock);
    return m_pictures;
  }

private:
  template <typename T>
  T Get(const char* name) const
  {
    return reinterpret_cast<T>(m_vulkan.get_instance_proc_addr(m_instance, name));
  }

  /* What a driver may be short of. Without the names it's hard to tell from a report. */
  void PrintLimits() const
  {
    VkPhysicalDeviceDescriptorIndexingProperties indexing{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_PROPERTIES};
    VkPhysicalDeviceSubgroupProperties subgroup{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES, &indexing};
    VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &subgroup};
    Get<PFN_vkGetPhysicalDeviceProperties2>("vkGetPhysicalDeviceProperties2")(m_gpu, &properties);
    std::fprintf(stderr,
                 "  indexing: non-uniform %u, update after bind %u, partly bound %u, variable count %u, "
                 "runtime array %u; scalar layout %u; null descriptor %u\n",
                 m_indexing.shaderSampledImageArrayNonUniformIndexing,
                 m_indexing.descriptorBindingSampledImageUpdateAfterBind,
                 m_indexing.descriptorBindingPartiallyBound,
                 m_indexing.descriptorBindingVariableDescriptorCount, m_indexing.runtimeDescriptorArray,
                 m_layout.scalarBlockLayout, m_robustness.nullDescriptor);
    std::fprintf(stderr,
                 "  update after bind: sampled images %u a set, %u a stage, resources %u a stage, %u in "
                 "all pools, native non-uniform %u; subgroups: stages %x, operations %x, size %u\n",
                 indexing.maxDescriptorSetUpdateAfterBindSampledImages,
                 indexing.maxPerStageDescriptorUpdateAfterBindSampledImages,
                 indexing.maxPerStageUpdateAfterBindResources,
                 indexing.maxUpdateAfterBindDescriptorsInAllPools,
                 indexing.shaderSampledImageArrayNonUniformIndexingNative, subgroup.supportedStages,
                 subgroup.supportedOperations, subgroup.subgroupSize);
  }

  /* Boto VR turns on no more than this (VulkanContext.cpp), so neither does the test. */
  void UseBotosFeatures()
  {
    const VkPhysicalDeviceFeatures has = m_features.features;
    VkPhysicalDeviceFeatures& on = m_features.features;
    on = {};
    on.dualSrcBlend = has.dualSrcBlend;
    on.independentBlend = has.independentBlend;
    on.geometryShader = has.geometryShader;
    on.samplerAnisotropy = has.samplerAnisotropy;
    on.fragmentStoresAndAtomics = has.fragmentStoresAndAtomics;
    on.sampleRateShading = has.sampleRateShading;
    on.shaderClipDistance = has.shaderClipDistance;
    on.depthClamp = has.depthClamp;
    on.textureCompressionBC = has.textureCompressionBC;
    on.shaderStorageImageExtendedFormats = has.shaderStorageImageExtendedFormats;

    const VkPhysicalDeviceDescriptorIndexingFeatures indexing = m_indexing;
    m_indexing = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_FEATURES, &m_layout};
    m_indexing.shaderSampledImageArrayNonUniformIndexing =
        indexing.shaderSampledImageArrayNonUniformIndexing;
    m_indexing.descriptorBindingSampledImageUpdateAfterBind =
        indexing.descriptorBindingSampledImageUpdateAfterBind;
    m_indexing.descriptorBindingPartiallyBound = indexing.descriptorBindingPartiallyBound;
    m_indexing.descriptorBindingVariableDescriptorCount =
        indexing.descriptorBindingVariableDescriptorCount;
    m_indexing.runtimeDescriptorArray = indexing.runtimeDescriptorArray;
    m_layout.pNext = nullptr; /* no robustness2 */
  }

  void BeginFrame(BotoN64View* view)
  {
    *view = {};
    view->stereo = m_stereo;
    view->width = m_stereo == BOTO_N64_EYES ? EyeSize() : 1280;
    view->height = m_stereo == BOTO_N64_EYES ? EyeSize() : 960;
    /* Eyes 64 mm apart before a screen 2 m wide. */
    view->screen_shift[0] = -0.032f;
    view->screen_shift[1] = 0.032f;
    static const char* const ratio = std::getenv("SCREEN_DISTANCE");
    view->screen_distance = ratio ? float(std::atof(ratio)) : 2.0f;
    view->units_per_metre = 100.0f;
    const float turn = m_head[3] * 3.14159265f / 180.0f;
    for (int i = 0; i < 2; ++i)
    {
      const float side = i ? 0.032f : -0.032f;
      view->eyes[i].offset[0] = m_head[0] / 100.0f + side * std::cos(turn);
      view->eyes[i].offset[1] = m_head[1] / 100.0f;
      view->eyes[i].offset[2] = m_head[2] / 100.0f - side * std::sin(turn);
      view->eyes[i].rotation[1] = std::sin(turn / 2);
      view->eyes[i].rotation[3] = std::cos(turn / 2);
      view->eyes[i].left = view->eyes[i].down = -1.0f;
      view->eyes[i].right = view->eyes[i].up = 1.0f;
    }
  }

  void Picture(const BotoN64Picture& picture)
  {
    std::lock_guard guard(m_lock);
    ++m_pictures;
    if (picture.hud) /* its size comes with it, only then */
    {
      m_hud = picture.hud;
      m_hud_width = picture.hud_width;
      m_hud_height = picture.hud_height;
    }
    if (m_keep.empty())
      return;
    Write(picture.eyes[0], picture.width, picture.height, picture.format, m_keep + "_0.png");
    if (picture.eyes[1])
      Write(picture.eyes[1], picture.width, picture.height, picture.format, m_keep + "_1.png");
    if (picture.eyes[1] && m_hud && picture.hud_visible)
      Write(m_hud, m_hud_width, m_hud_height, picture.format, m_keep + "_hud.png");
    m_keep.clear();
  }

  void Write(VkImage image, uint32_t width, uint32_t height, VkFormat format, const std::string& path)
  {
    const VkDeviceSize size = VkDeviceSize(width) * height * 4;
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size = size;
    info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    VkBuffer buffer;
    Get<PFN_vkCreateBuffer>("vkCreateBuffer")(m_device, &info, nullptr, &buffer);
    VkMemoryRequirements needs;
    Get<PFN_vkGetBufferMemoryRequirements>("vkGetBufferMemoryRequirements")(m_device, buffer, &needs);
    VkPhysicalDeviceMemoryProperties types;
    Get<PFN_vkGetPhysicalDeviceMemoryProperties>("vkGetPhysicalDeviceMemoryProperties")(m_gpu, &types);
    constexpr VkMemoryPropertyFlags wanted =
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocate.allocationSize = needs.size;
    while (!(needs.memoryTypeBits & (1u << allocate.memoryTypeIndex)) ||
           (types.memoryTypes[allocate.memoryTypeIndex].propertyFlags & wanted) != wanted)
      ++allocate.memoryTypeIndex;
    VkDeviceMemory memory;
    Get<PFN_vkAllocateMemory>("vkAllocateMemory")(m_device, &allocate, nullptr, &memory);
    Get<PFN_vkBindBufferMemory>("vkBindBufferMemory")(m_device, buffer, memory, 0);

    VkCommandBufferAllocateInfo command{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    command.commandPool = m_pool;
    command.commandBufferCount = 1;
    VkCommandBuffer commands;
    Get<PFN_vkAllocateCommandBuffers>("vkAllocateCommandBuffers")(m_device, &command, &commands);
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    Get<PFN_vkBeginCommandBuffer>("vkBeginCommandBuffer")(commands, &begin);

    const auto barrier = Get<PFN_vkCmdPipelineBarrier>("vkCmdPipelineBarrier");
    VkImageMemoryBarrier change{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    change.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    change.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    change.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    change.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    change.srcQueueFamilyIndex = change.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    change.image = image;
    change.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    barrier(commands, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr,
            0, nullptr, 1, &change);
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {width, height, 1};
    Get<PFN_vkCmdCopyImageToBuffer>("vkCmdCopyImageToBuffer")(
        commands, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &region);
    std::swap(change.oldLayout, change.newLayout);
    change.srcAccessMask = 0;
    change.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT;
    barrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr,
            0, nullptr, 1, &change);
    Get<PFN_vkEndCommandBuffer>("vkEndCommandBuffer")(commands);

    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &commands;
    VkResult result;
    {
      std::lock_guard guard(m_queue_lock);
      Get<PFN_vkQueueSubmit>("vkQueueSubmit")(m_queue, 1, &submit, VK_NULL_HANDLE);
      result = Get<PFN_vkQueueWaitIdle>("vkQueueWaitIdle")(m_queue);
    }
    void* data = nullptr;
    Get<PFN_vkMapMemory>("vkMapMemory")(m_device, memory, 0, size, 0, &data);
    std::vector<uint8_t> pixels(size);
    std::memcpy(pixels.data(), data, size);
    const bool bgra = format == VK_FORMAT_B8G8R8A8_UNORM || format == VK_FORMAT_B8G8R8A8_SRGB;
    for (size_t i = 0; bgra && i < size; i += 4)
      std::swap(pixels[i], pixels[i + 2]);
    for (size_t i = 3; image != m_hud && i < size; i += 4)
      pixels[i] = 255; /* only the HUD's alpha means anything */
    const bool written = stbi_write_png(path.c_str(), int(width), int(height), 4, pixels.data(),
                                        int(width) * 4) != 0;
    std::printf("  %s: %ux%u%s%s\n", path.c_str(), width, height, result == VK_SUCCESS ? "" : ", GPU LOST",
                written ? "" : ", NOT WRITTEN");

    Get<PFN_vkFreeCommandBuffers>("vkFreeCommandBuffers")(m_device, m_pool, 1, &commands);
    Get<PFN_vkDestroyBuffer>("vkDestroyBuffer")(m_device, buffer, nullptr);
    Get<PFN_vkFreeMemory>("vkFreeMemory")(m_device, memory, nullptr);
  }

  const int m_stereo; /* BotoN64View's */
  float m_head[4];    /* centimetres, and degrees */
  BotoN64Vulkan m_vulkan{};
  BotoN64Video m_video{};
  VkInstance m_instance = VK_NULL_HANDLE;
  VkPhysicalDevice m_gpu = VK_NULL_HANDLE;
  VkDevice m_device = VK_NULL_HANDLE;
  VkQueue m_queue = VK_NULL_HANDLE;
  VkCommandPool m_pool = VK_NULL_HANDLE;
  uint32_t m_family = 0;
  std::vector<const char*> m_extensions;
  VkPhysicalDeviceFeatures2 m_features{};
  VkPhysicalDeviceDescriptorIndexingFeatures m_indexing{};
  VkPhysicalDeviceScalarBlockLayoutFeatures m_layout{};
  VkPhysicalDeviceRobustness2FeaturesEXT m_robustness{};
  std::mutex m_queue_lock;

  mutable std::mutex m_lock;
  std::string m_keep;
  int m_pictures = 0;
  VkImage m_hud = VK_NULL_HANDLE;
  uint32_t m_hud_width = 0, m_hud_height = 0;
};
}  // namespace

std::unique_ptr<TestVulkan> TestVulkan::Create(int stereo, const float head[4])
{
  auto vulkan = std::make_unique<Impl>(stereo, head);
  if (!vulkan->Open())
  {
    std::fprintf(stderr, "No Vulkan device\n");
    return nullptr;
  }
  return vulkan;
}
