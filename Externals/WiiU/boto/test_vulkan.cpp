/* Copyright 2026 Boto VR
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "test_vulkan.h"

#include <dlfcn.h>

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
/* What Boto VR switches on for Wii U games, as far as the GPU has it (VulkanContext.cpp). */
constexpr const char* EXTENSIONS[] = {
    VK_KHR_SAMPLER_MIRROR_CLAMP_TO_EDGE_EXTENSION_NAME,
    VK_KHR_DRIVER_PROPERTIES_EXTENSION_NAME,
    VK_KHR_SHADER_FLOAT_CONTROLS_EXTENSION_NAME,
    VK_KHR_VERTEX_ATTRIBUTE_DIVISOR_EXTENSION_NAME,
    VK_EXT_DEPTH_RANGE_UNRESTRICTED_EXTENSION_NAME,
    VK_EXT_CUSTOM_BORDER_COLOR_EXTENSION_NAME,
    VK_EXT_PIPELINE_CREATION_CACHE_CONTROL_EXTENSION_NAME,
    VK_EXT_DEPTH_CLIP_ENABLE_EXTENSION_NAME,
    VK_EXT_PIPELINE_ROBUSTNESS_EXTENSION_NAME,
    VK_EXT_ATTACHMENT_FEEDBACK_LOOP_LAYOUT_EXTENSION_NAME,
    VK_EXT_ATTACHMENT_FEEDBACK_LOOP_DYNAMIC_STATE_EXTENSION_NAME};

class Impl final : public TestVulkan
{
public:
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
    void* const loader = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
    if (!loader)
      return false;
    m_vulkan.get_instance_proc_addr =
        reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(loader, "vkGetInstanceProcAddr"));

    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.apiVersion = VK_API_VERSION_1_1; /* Boto VR's */
    VkInstanceCreateInfo instance{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    instance.pApplicationInfo = &app;
    const char* const validation = "VK_LAYER_KHRONOS_validation";
    if (std::getenv("VALIDATE")) /* what it finds goes to stdout */
    {
      instance.enabledLayerCount = 1;
      instance.ppEnabledLayerNames = &validation;
    }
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
    {
      if (std::any_of(extension.begin(), extension.end(), [&](const VkExtensionProperties& e) {
            return std::strcmp(e.extensionName, name) == 0;
          }))
        m_extensions.push_back(name);
      else
        std::fprintf(stderr, "  without %s\n", name);
    }

    ChooseFeatures();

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
    m_video.width[BOTO_WIIU_TV] = 1920;
    m_video.height[BOTO_WIIU_TV] = 1080;
    m_video.width[BOTO_WIIU_GAMEPAD] = 854;
    m_video.height[BOTO_WIIU_GAMEPAD] = 480;
    m_video.picture = [](void* user, const BotoWiiUPicture* picture) {
      static_cast<Impl*>(user)->Picture(*picture);
    };
    return true;
  }

  const BotoWiiUVulkan* Vulkan() const override { return &m_vulkan; }
  const BotoWiiUVideo* Video() const override { return &m_video; }

  void Start() override
  {
    std::lock_guard guard(m_lock);
    for (int screen = 0; screen < 2; ++screen)
    {
      m_keep[screen].clear();
      m_pictures[screen] = 0;
    }
  }
  void Keep(const std::string& path) override
  {
    std::lock_guard guard(m_lock);
    m_keep[BOTO_WIIU_TV] = path + "_tv.png";
    m_keep[BOTO_WIIU_GAMEPAD] = path + "_gamepad.png";
  }
  int Pictures(int screen) const override
  {
    std::lock_guard guard(m_lock);
    return m_pictures[screen];
  }

private:
  template <typename T>
  T Get(const char* name) const
  {
    return reinterpret_cast<T>(m_vulkan.get_instance_proc_addr(m_instance, name));
  }

  bool Has(const char* name) const
  {
    return std::any_of(m_extensions.begin(), m_extensions.end(),
                       [name](const char* e) { return std::strcmp(e, name) == 0; });
  }

  template <typename T>
  void Chain(T& features, VkStructureType type, const char* extension)
  {
    if (!Has(extension))
      return;
    features = {type, m_features.pNext};
    m_features.pNext = &features;
  }

  void ChooseFeatures()
  {
    m_features = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    Chain(m_border, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CUSTOM_BORDER_COLOR_FEATURES_EXT,
          VK_EXT_CUSTOM_BORDER_COLOR_EXTENSION_NAME);
    Chain(m_cache_control, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_CREATION_CACHE_CONTROL_FEATURES,
          VK_EXT_PIPELINE_CREATION_CACHE_CONTROL_EXTENSION_NAME);
    Chain(m_robustness, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_ROBUSTNESS_FEATURES_EXT,
          VK_EXT_PIPELINE_ROBUSTNESS_EXTENSION_NAME);
    Chain(m_loop, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ATTACHMENT_FEEDBACK_LOOP_LAYOUT_FEATURES_EXT,
          VK_EXT_ATTACHMENT_FEEDBACK_LOOP_LAYOUT_EXTENSION_NAME);
    Chain(m_loop_state,
          VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ATTACHMENT_FEEDBACK_LOOP_DYNAMIC_STATE_FEATURES_EXT,
          VK_EXT_ATTACHMENT_FEEDBACK_LOOP_DYNAMIC_STATE_EXTENSION_NAME);
    Chain(m_divisor, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VERTEX_ATTRIBUTE_DIVISOR_FEATURES_KHR,
          VK_KHR_VERTEX_ATTRIBUTE_DIVISOR_EXTENSION_NAME);
    Chain(m_clip, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_CLIP_ENABLE_FEATURES_EXT,
          VK_EXT_DEPTH_CLIP_ENABLE_EXTENSION_NAME);
    Get<PFN_vkGetPhysicalDeviceFeatures2>("vkGetPhysicalDeviceFeatures2")(m_gpu, &m_features);

    const VkPhysicalDeviceFeatures has = m_features.features;
    VkPhysicalDeviceFeatures& on = m_features.features;
    on = {};
    /* Boto VR's own. */
    on.dualSrcBlend = has.dualSrcBlend;
    on.independentBlend = has.independentBlend;
    on.geometryShader = has.geometryShader;
    on.samplerAnisotropy = has.samplerAnisotropy;
    on.fragmentStoresAndAtomics = has.fragmentStoresAndAtomics;
    on.sampleRateShading = has.sampleRateShading;
    on.shaderClipDistance = has.shaderClipDistance;
    on.depthClamp = has.depthClamp;
    on.textureCompressionBC = has.textureCompressionBC;
    /* Cemu's. */
    on.imageCubeArray = has.imageCubeArray;
    on.depthBiasClamp = has.depthBiasClamp;
    on.logicOp = has.logicOp;
    on.occlusionQueryPrecise = has.occlusionQueryPrecise;
    on.vertexPipelineStoresAndAtomics = has.vertexPipelineStoresAndAtomics;
    on.robustBufferAccess = has.robustBufferAccess && !m_robustness.pipelineRobustness;
  }

  void Picture(const BotoWiiUPicture& picture)
  {
    if (!picture.image)
      return; /* the images go; nothing here is using them */
    std::lock_guard guard(m_lock);
    ++m_pictures[picture.screen];
    std::string& keep = m_keep[picture.screen];
    if (keep.empty())
      return;
    Write(picture.image, picture.width, picture.height, picture.format, keep);
    keep.clear();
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
    for (size_t i = 3; i < size; i += 4)
      pixels[i] = 255;
    const bool written = stbi_write_png(path.c_str(), int(width), int(height), 4, pixels.data(),
                                        int(width) * 4) != 0;
    std::printf("  %s: %ux%u%s%s\n", path.c_str(), width, height, result == VK_SUCCESS ? "" : ", GPU LOST",
                written ? "" : ", NOT WRITTEN");

    Get<PFN_vkFreeCommandBuffers>("vkFreeCommandBuffers")(m_device, m_pool, 1, &commands);
    Get<PFN_vkDestroyBuffer>("vkDestroyBuffer")(m_device, buffer, nullptr);
    Get<PFN_vkFreeMemory>("vkFreeMemory")(m_device, memory, nullptr);
  }

  BotoWiiUVulkan m_vulkan{};
  BotoWiiUVideo m_video{};
  VkInstance m_instance = VK_NULL_HANDLE;
  VkPhysicalDevice m_gpu = VK_NULL_HANDLE;
  VkDevice m_device = VK_NULL_HANDLE;
  VkQueue m_queue = VK_NULL_HANDLE;
  VkCommandPool m_pool = VK_NULL_HANDLE;
  uint32_t m_family = 0;
  std::vector<const char*> m_extensions;
  VkPhysicalDeviceFeatures2 m_features{};
  VkPhysicalDeviceCustomBorderColorFeaturesEXT m_border{};
  VkPhysicalDevicePipelineCreationCacheControlFeatures m_cache_control{};
  VkPhysicalDevicePipelineRobustnessFeaturesEXT m_robustness{};
  VkPhysicalDeviceAttachmentFeedbackLoopLayoutFeaturesEXT m_loop{};
  VkPhysicalDeviceAttachmentFeedbackLoopDynamicStateFeaturesEXT m_loop_state{};
  VkPhysicalDeviceVertexAttributeDivisorFeaturesKHR m_divisor{};
  VkPhysicalDeviceDepthClipEnableFeaturesEXT m_clip{};
  std::mutex m_queue_lock;

  mutable std::mutex m_lock;
  std::string m_keep[2];
  int m_pictures[2]{};
};
}  // namespace

std::unique_ptr<TestVulkan> TestVulkan::Create()
{
  auto vulkan = std::make_unique<Impl>();
  if (!vulkan->Open())
  {
    std::fprintf(stderr, "No Vulkan device\n");
    return nullptr;
  }
  return vulkan;
}
