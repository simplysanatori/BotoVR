/* Copyright 2026 Boto VR
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "vulkan_host.h"

#include <algorithm>
#include <cstring>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "Cafe/HW/Latte/Renderer/Vulkan/VulkanAPI.h"
#include "Cemu/Logging/CemuLogging.h"
#include "host.h"

namespace
{
BotoWiiUVulkan s_host{};
BotoWiiUVideo s_video{};
std::vector<std::string> s_extension_names; /* the caller's list may go */
VkPhysicalDeviceFeatures s_features{};
/* The device has VK_EXT_vertex_attribute_divisor only, as some of Android's drivers do. Cemu is told of the
 * KHR one: the structures are the same, but for the properties. */
bool s_old_divisor = false;

constexpr VkFormat PICTURE_FORMAT = VK_FORMAT_R8G8B8A8_UNORM;
/* One that Boto may still copy from, the next one after it, and the one being drawn. */
constexpr uint32_t PICTURES = 3;

template <typename T>
T Real(const char* name)
{
  const auto device_proc = reinterpret_cast<PFN_vkGetDeviceProcAddr>(
      s_host.get_instance_proc_addr(s_host.instance, "vkGetDeviceProcAddr"));
  PFN_vkVoidFunction function = device_proc(s_host.device, name);
  if (!function)
    function = s_host.get_instance_proc_addr(s_host.instance, name);
  return reinterpret_cast<T>(function);
}
#define REAL(name) Real<PFN_##name>(#name)

class QueueLock
{
public:
  QueueLock() { s_host.lock_queue(s_host.user); }
  ~QueueLock() { s_host.unlock_queue(s_host.user); }
  QueueLock(const QueueLock&) = delete;
};

struct Surface
{
  int screen;
};

struct Swapchain
{
  int screen;
  uint32_t width, height;
  VkImage images[PICTURES];
  VkDeviceMemory memory[PICTURES];
  uint32_t next;
  uint32_t layers; /* of the one being drawn */
};

template <typename Handle, typename T>
Handle ToHandle(T* object)
{
  return reinterpret_cast<Handle>(object);
}
Swapchain* From(VkSwapchainKHR handle)
{
  return reinterpret_cast<Swapchain*>(handle);
}

PFN_vkQueueSubmit s_queue_submit;

/* The instance and the device */

VKAPI_ATTR VkResult VKAPI_CALL CreateInstance(const VkInstanceCreateInfo*, const VkAllocationCallbacks*,
                                              VkInstance* instance)
{
  *instance = s_host.instance;
  return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL DestroyInstance(VkInstance, const VkAllocationCallbacks*) {}

VKAPI_ATTR VkResult VKAPI_CALL EnumerateInstanceVersion(uint32_t* version)
{
  *version = VK_API_VERSION_1_1; /* Boto's */
  return VK_SUCCESS;
}

template <typename T>
VkResult Enumerate(const T* items, uint32_t available, uint32_t* count, T* out)
{
  if (!out)
  {
    *count = available;
    return VK_SUCCESS;
  }
  *count = std::min(*count, available);
  std::copy_n(items, *count, out);
  return *count < available ? VK_INCOMPLETE : VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL EnumerateInstanceExtensionProperties(const char*, uint32_t* count,
                                                                    VkExtensionProperties* out)
{
  constexpr VkExtensionProperties surface{VK_KHR_SURFACE_EXTENSION_NAME, 1};
  return Enumerate(&surface, 1, count, out);
}

VKAPI_ATTR VkResult VKAPI_CALL EnumeratePhysicalDevices(VkInstance, uint32_t* count,
                                                        VkPhysicalDevice* out)
{
  return Enumerate(&s_host.physical_device, 1, count, out);
}

VKAPI_ATTR VkResult VKAPI_CALL EnumerateDeviceExtensionProperties(VkPhysicalDevice, const char*,
                                                                  uint32_t* count,
                                                                  VkExtensionProperties* out)
{
  std::vector<VkExtensionProperties> list;
  const auto add = [&list](std::string_view name) {
    VkExtensionProperties extension{};
    name.copy(extension.extensionName, VK_MAX_EXTENSION_NAME_SIZE - 1);
    extension.specVersion = 1;
    list.push_back(extension);
  };
  add(VK_KHR_SWAPCHAIN_EXTENSION_NAME); /* this file's */
  for (const std::string& name : s_extension_names)
  {
    if (name != VK_KHR_SWAPCHAIN_EXTENSION_NAME)
      add(name);
  }
  return Enumerate(list.data(), uint32_t(list.size()), count, out);
}

/* The structures Cemu asks about. */
size_t FeatureSize(VkStructureType type)
{
  switch (type)
  {
  case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CUSTOM_BORDER_COLOR_FEATURES_EXT:
    return sizeof(VkPhysicalDeviceCustomBorderColorFeaturesEXT);
  case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_CREATION_CACHE_CONTROL_FEATURES:
    return sizeof(VkPhysicalDevicePipelineCreationCacheControlFeatures);
  case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_FEATURES_KHR:
    return sizeof(VkPhysicalDevicePresentIdFeaturesKHR);
  case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_WAIT_FEATURES_KHR:
    return sizeof(VkPhysicalDevicePresentWaitFeaturesKHR);
  case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_ROBUSTNESS_FEATURES_EXT:
    return sizeof(VkPhysicalDevicePipelineRobustnessFeaturesEXT);
  case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ATTACHMENT_FEEDBACK_LOOP_DYNAMIC_STATE_FEATURES_EXT:
    return sizeof(VkPhysicalDeviceAttachmentFeedbackLoopDynamicStateFeaturesEXT);
  case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ATTACHMENT_FEEDBACK_LOOP_LAYOUT_FEATURES_EXT:
    return sizeof(VkPhysicalDeviceAttachmentFeedbackLoopLayoutFeaturesEXT);
  case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VERTEX_ATTRIBUTE_DIVISOR_FEATURES_KHR:
    return sizeof(VkPhysicalDeviceVertexAttributeDivisorFeaturesKHR);
  case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_FEATURES:
    return sizeof(VkPhysicalDeviceMultiviewFeatures);
  default:
    return 0;
  }
}

VKAPI_ATTR void VKAPI_CALL GetPhysicalDeviceFeatures2(VkPhysicalDevice, VkPhysicalDeviceFeatures2* out)
{
  constexpr size_t HEAD = sizeof(VkBaseOutStructure);
  out->features = s_features;
  for (auto* asked = static_cast<VkBaseOutStructure*>(out->pNext); asked; asked = asked->pNext)
  {
    const size_t size = FeatureSize(asked->sType);
    if (size == 0)
    {
      cemuLog_log(LogType::Force, "Vulkan: features of an unknown kind asked for ({})",
                  int(asked->sType));
      continue;
    }
    std::memset(reinterpret_cast<char*>(asked) + HEAD, 0, size - HEAD);
    for (auto* on = static_cast<const VkBaseInStructure*>(s_host.features->pNext); on; on = on->pNext)
    {
      if (on->sType == asked->sType)
        std::memcpy(reinterpret_cast<char*>(asked) + HEAD, reinterpret_cast<const char*>(on) + HEAD,
                    size - HEAD);
    }
  }
}

VKAPI_ATTR void VKAPI_CALL GetPhysicalDeviceProperties2(VkPhysicalDevice device,
                                                        VkPhysicalDeviceProperties2* out)
{
  const auto real = REAL(vkGetPhysicalDeviceProperties2);
  real(device, out);
  if (!s_old_divisor)
    return;
  for (auto* asked = static_cast<VkBaseOutStructure*>(out->pNext); asked; asked = asked->pNext)
  {
    if (asked->sType != VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VERTEX_ATTRIBUTE_DIVISOR_PROPERTIES_KHR)
      continue;
    VkPhysicalDeviceVertexAttributeDivisorPropertiesEXT old{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VERTEX_ATTRIBUTE_DIVISOR_PROPERTIES_EXT};
    VkPhysicalDeviceProperties2 all{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &old};
    real(device, &all);
    auto* const divisor = reinterpret_cast<VkPhysicalDeviceVertexAttributeDivisorPropertiesKHR*>(asked);
    divisor->maxVertexAttribDivisor = old.maxVertexAttribDivisor;
    divisor->supportsNonZeroFirstInstance = VK_TRUE; /* always, in the older one */
  }
}

VKAPI_ATTR VkResult VKAPI_CALL CreateDevice(VkPhysicalDevice, const VkDeviceCreateInfo* info,
                                            const VkAllocationCallbacks*, VkDevice* device)
{
  /* It is made already. What Cemu switches on without asking first shows here. */
  const auto* wanted = reinterpret_cast<const VkBool32*>(info->pEnabledFeatures);
  const auto* on = reinterpret_cast<const VkBool32*>(&s_features);
  for (size_t i = 0; wanted && i < sizeof(s_features) / sizeof(VkBool32); ++i)
  {
    if (wanted[i] && !on[i])
      cemuLog_log(LogType::Force, "Vulkan: feature {} of VkPhysicalDeviceFeatures is off", i);
  }
  for (uint32_t i = 0; i < info->enabledExtensionCount; ++i)
  {
    const std::string_view name = info->ppEnabledExtensionNames[i];
    if (name != VK_KHR_SWAPCHAIN_EXTENSION_NAME &&
        std::find(s_extension_names.begin(), s_extension_names.end(), name) == s_extension_names.end())
      cemuLog_log(LogType::Force, "Vulkan: {} is off", name);
  }
  *device = s_host.device;
  return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL DestroyDevice(VkDevice, const VkAllocationCallbacks*) {}

VKAPI_ATTR VkResult VKAPI_CALL DeviceWaitIdle(VkDevice)
{
  /* All Cemu does is in this one queue. */
  QueueLock lock;
  return REAL(vkQueueWaitIdle)(s_host.queue);
}

VKAPI_ATTR void VKAPI_CALL GetDeviceQueue(VkDevice, uint32_t, uint32_t, VkQueue* queue)
{
  *queue = s_host.queue;
}

VKAPI_ATTR void VKAPI_CALL GetPhysicalDeviceQueueFamilyProperties(VkPhysicalDevice device,
                                                                  uint32_t* count,
                                                                  VkQueueFamilyProperties* out)
{
  REAL(vkGetPhysicalDeviceQueueFamilyProperties)(device, count, out);
  for (uint32_t i = 0; out && i < *count; ++i)
  {
    if (i != s_host.queue_family)
      out[i].queueFlags = 0; /* so that it takes Boto's */
  }
}

VKAPI_ATTR VkResult VKAPI_CALL QueueSubmit(VkQueue queue, uint32_t count, const VkSubmitInfo* submits,
                                           VkFence fence)
{
  QueueLock lock;
  return s_queue_submit(queue, count, submits, fence);
}

/* The screens */

VKAPI_ATTR void VKAPI_CALL DestroySurface(VkInstance, VkSurfaceKHR surface, const VkAllocationCallbacks*)
{
  delete reinterpret_cast<Surface*>(surface);
}

VKAPI_ATTR VkResult VKAPI_CALL GetPhysicalDeviceSurfaceSupport(VkPhysicalDevice, uint32_t family,
                                                               VkSurfaceKHR, VkBool32* supported)
{
  *supported = family == s_host.queue_family;
  return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL GetPhysicalDeviceSurfaceCapabilities(VkPhysicalDevice, VkSurfaceKHR,
                                                                    VkSurfaceCapabilitiesKHR* out)
{
  *out = {};
  out->minImageCount = out->maxImageCount = PICTURES;
  out->currentExtent = {UINT32_MAX, UINT32_MAX}; /* the swapchain's own */
  out->minImageExtent = {1, 1};
  out->maxImageExtent = {16384, 16384};
  out->maxImageArrayLayers = 1;
  out->supportedTransforms = out->currentTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
  out->supportedCompositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
  out->supportedUsageFlags = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL GetPhysicalDeviceSurfaceFormats(VkPhysicalDevice, VkSurfaceKHR,
                                                               uint32_t* count, VkSurfaceFormatKHR* out)
{
  constexpr VkSurfaceFormatKHR format{PICTURE_FORMAT, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR};
  return Enumerate(&format, 1, count, out);
}

VKAPI_ATTR VkResult VKAPI_CALL GetPhysicalDeviceSurfacePresentModes(VkPhysicalDevice, VkSurfaceKHR,
                                                                    uint32_t* count,
                                                                    VkPresentModeKHR* out)
{
  constexpr VkPresentModeKHR modes[] = {VK_PRESENT_MODE_FIFO_KHR, VK_PRESENT_MODE_IMMEDIATE_KHR};
  return Enumerate(modes, 2, count, out);
}

VKAPI_ATTR void VKAPI_CALL DestroySwapchain(VkDevice device, VkSwapchainKHR handle,
                                            const VkAllocationCallbacks*)
{
  Swapchain* const chain = From(handle);
  if (!chain)
    return;
  const BotoWiiUPicture none{chain->screen, VK_NULL_HANDLE, 0, 0, PICTURE_FORMAT, 0};
  s_video.picture(s_video.user, &none);
  DeviceWaitIdle(device); /* the copies made of them */
  for (uint32_t i = 0; i < PICTURES; ++i)
  {
    if (chain->images[i])
      REAL(vkDestroyImage)(device, chain->images[i], nullptr);
    if (chain->memory[i])
      REAL(vkFreeMemory)(device, chain->memory[i], nullptr);
  }
  delete chain;
}

VKAPI_ATTR VkResult VKAPI_CALL CreateSwapchain(VkDevice device, const VkSwapchainCreateInfoKHR* info,
                                               const VkAllocationCallbacks*, VkSwapchainKHR* out)
{
  VkPhysicalDeviceMemoryProperties types;
  REAL(vkGetPhysicalDeviceMemoryProperties)(s_host.physical_device, &types);
  auto* const chain = new Swapchain{};
  chain->screen = reinterpret_cast<Surface*>(info->surface)->screen;
  chain->width = info->imageExtent.width;
  chain->height = info->imageExtent.height;
  for (uint32_t i = 0; i < PICTURES; ++i)
  {
    VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    image.imageType = VK_IMAGE_TYPE_2D;
    image.format = info->imageFormat;
    image.extent = {chain->width, chain->height, 1};
    image.mipLevels = 1;
    image.arrayLayers = 2;
    image.samples = VK_SAMPLE_COUNT_1_BIT;
    image.usage = info->imageUsage | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    VkResult result = REAL(vkCreateImage)(device, &image, nullptr, &chain->images[i]);
    if (result == VK_SUCCESS)
    {
      VkMemoryRequirements needs;
      REAL(vkGetImageMemoryRequirements)(device, chain->images[i], &needs);
      VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
      allocate.allocationSize = needs.size;
      while (allocate.memoryTypeIndex < types.memoryTypeCount &&
             (!(needs.memoryTypeBits & (1u << allocate.memoryTypeIndex)) ||
              !(types.memoryTypes[allocate.memoryTypeIndex].propertyFlags &
                VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)))
        ++allocate.memoryTypeIndex;
      result = REAL(vkAllocateMemory)(device, &allocate, nullptr, &chain->memory[i]);
    }
    if (result == VK_SUCCESS)
      result = REAL(vkBindImageMemory)(device, chain->images[i], chain->memory[i], 0);
    if (result != VK_SUCCESS)
    {
      DestroySwapchain(device, ToHandle<VkSwapchainKHR>(chain), nullptr);
      return result;
    }
  }
  *out = ToHandle<VkSwapchainKHR>(chain);
  return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL GetSwapchainImages(VkDevice, VkSwapchainKHR chain, uint32_t* count,
                                                  VkImage* out)
{
  return Enumerate(From(chain)->images, PICTURES, count, out);
}

VKAPI_ATTR VkResult VKAPI_CALL AcquireNextImage(VkDevice, VkSwapchainKHR handle, uint64_t,
                                                VkSemaphore semaphore, VkFence fence, uint32_t* index)
{
  Swapchain* const chain = From(handle);
  *index = chain->next;
  chain->layers = 1;
  chain->next = (chain->next + 1) % PICTURES;
  /* A signal comes after all that is in the queue already, so after Boto's copy too. */
  VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
  submit.signalSemaphoreCount = semaphore ? 1 : 0;
  submit.pSignalSemaphores = &semaphore;
  return QueueSubmit(s_host.queue, 1, &submit, fence);
}

VKAPI_ATTR VkResult VKAPI_CALL QueuePresent(VkQueue queue, const VkPresentInfoKHR* info)
{
  /* Boto's copy comes after this in the queue, and so after all the drawing. The wait only leaves the
   * semaphore as it was. */
  const std::vector<VkPipelineStageFlags> stages(info->waitSemaphoreCount,
                                                 VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
  VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
  submit.waitSemaphoreCount = info->waitSemaphoreCount;
  submit.pWaitSemaphores = info->pWaitSemaphores;
  submit.pWaitDstStageMask = stages.data();
  const VkResult result = QueueSubmit(queue, 1, &submit, VK_NULL_HANDLE);
  if (result != VK_SUCCESS)
    return result;
  for (uint32_t i = 0; i < info->swapchainCount; ++i)
  {
    const Swapchain* const chain = From(info->pSwapchains[i]);
    const BotoWiiUPicture picture{chain->screen, chain->images[info->pImageIndices[i]], chain->width,
                                  chain->height, PICTURE_FORMAT, chain->layers};
    s_video.picture(s_video.user, &picture);
  }
  return VK_SUCCESS;
}

/* The table */

PFN_vkVoidFunction Find(std::string_view name);

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetInstanceProcAddr(VkInstance, const char* name)
{
  return Find(name);
}
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetDeviceProcAddr(VkDevice, const char* name)
{
  return Find(name);
}

struct Entry
{
  std::string_view name;
  PFN_vkVoidFunction function;
};
/* The type check is in the initializer: a wrapper of another shape doesn't compile. */
#define OURS(name, function)                                                                                 \
  Entry                                                                                                      \
  {                                                                                                          \
    #name, reinterpret_cast<PFN_vkVoidFunction>(static_cast<PFN_##name>(function))                           \
  }

PFN_vkVoidFunction Find(std::string_view name)
{
  static const Entry entries[] = {
      OURS(vkGetInstanceProcAddr, GetInstanceProcAddr),
      OURS(vkGetDeviceProcAddr, GetDeviceProcAddr),
      OURS(vkCreateInstance, CreateInstance),
      OURS(vkDestroyInstance, DestroyInstance),
      OURS(vkEnumerateInstanceVersion, EnumerateInstanceVersion),
      OURS(vkEnumerateInstanceExtensionProperties, EnumerateInstanceExtensionProperties),
      OURS(vkEnumeratePhysicalDevices, EnumeratePhysicalDevices),
      OURS(vkEnumerateDeviceExtensionProperties, EnumerateDeviceExtensionProperties),
      OURS(vkGetPhysicalDeviceFeatures2, GetPhysicalDeviceFeatures2),
      OURS(vkGetPhysicalDeviceProperties2, GetPhysicalDeviceProperties2),
      OURS(vkGetPhysicalDeviceQueueFamilyProperties, GetPhysicalDeviceQueueFamilyProperties),
      OURS(vkCreateDevice, CreateDevice),
      OURS(vkDestroyDevice, DestroyDevice),
      OURS(vkDeviceWaitIdle, DeviceWaitIdle),
      OURS(vkGetDeviceQueue, GetDeviceQueue),
      OURS(vkQueueSubmit, QueueSubmit),
      OURS(vkDestroySurfaceKHR, DestroySurface),
      OURS(vkGetPhysicalDeviceSurfaceSupportKHR, GetPhysicalDeviceSurfaceSupport),
      OURS(vkGetPhysicalDeviceSurfaceCapabilitiesKHR, GetPhysicalDeviceSurfaceCapabilities),
      OURS(vkGetPhysicalDeviceSurfaceFormatsKHR, GetPhysicalDeviceSurfaceFormats),
      OURS(vkGetPhysicalDeviceSurfacePresentModesKHR, GetPhysicalDeviceSurfacePresentModes),
      OURS(vkCreateSwapchainKHR, CreateSwapchain),
      OURS(vkDestroySwapchainKHR, DestroySwapchain),
      OURS(vkGetSwapchainImagesKHR, GetSwapchainImages),
      OURS(vkAcquireNextImageKHR, AcquireNextImage),
      OURS(vkQueuePresentKHR, QueuePresent),
  };
  const auto* const entry = std::find_if(std::begin(entries), std::end(entries),
                                         [name](const Entry& e) { return e.name == name; });
  return entry != std::end(entries) ? entry->function :
                                      Real<PFN_vkVoidFunction>(std::string(name).c_str());
}
}  // namespace

void SetVulkanHost(const BotoWiiUVulkan& vulkan, const BotoWiiUVideo& video)
{
  s_host = vulkan;
  s_video = video;
  s_extension_names.assign(vulkan.device_extensions,
                           vulkan.device_extensions + vulkan.device_extension_count);
  const auto has = [](std::string_view name) {
    return std::find(s_extension_names.begin(), s_extension_names.end(), name) != s_extension_names.end();
  };
  s_old_divisor = has(VK_EXT_VERTEX_ATTRIBUTE_DIVISOR_EXTENSION_NAME) &&
                  !has(VK_KHR_VERTEX_ATTRIBUTE_DIVISOR_EXTENSION_NAME);
  if (s_old_divisor)
    s_extension_names.push_back(VK_KHR_VERTEX_ATTRIBUTE_DIVISOR_EXTENSION_NAME);
  s_features = vulkan.features->features;
  s_queue_submit = REAL(vkQueueSubmit);
}

VkSurfaceKHR BotoHost::CreateSurface(bool gamepad)
{
  return ToHandle<VkSurfaceKHR>(new Surface{gamepad ? BOTO_WIIU_GAMEPAD : BOTO_WIIU_TV});
}

void BotoHost::HasRightPicture(VkSwapchainKHR swapchain)
{
  From(swapchain)->layers = 2;
}

/* In place of those in VulkanAPI.cpp. The device is there from the start, so one of them does it all. */
bool InitializeGlobalVulkan()
{
#define VKFUNC_DEFINE_CUSTOM(function) function = reinterpret_cast<PFN_##function>(Find(#function))
#include "Cafe/HW/Latte/Renderer/Vulkan/VulkanAPI.h"
  g_vulkan_available = true;
  return true;
}
bool InitializeInstanceVulkan(VkInstance)
{
  return true;
}
bool InitializeDeviceVulkan(VkDevice)
{
  return true;
}
