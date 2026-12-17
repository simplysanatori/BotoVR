// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "VideoCommon/VR/VRHome.h"

#if defined(ENABLE_VR) && defined(__linux__)

// VulkanLoader.h must come first: it defines VK_NO_PROTOTYPES before vulkan.h.
#include "VideoBackends/Vulkan/VulkanLoader.h"

#ifdef ANDROID
#include <jni.h>
#endif
#define XR_USE_GRAPHICS_API_VULKAN
#ifdef ANDROID
#define XR_USE_PLATFORM_ANDROID
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <sstream>
#include <thread>
#include <utility>
#include <vector>

#include <openxr/openxr_platform.h>

// Xlib (through the Vulkan headers on Linux) makes these words macros.
#undef Always
#undef Bool
#undef None
#undef Status
#undef Success

#include "Common/Config/Config.h"
#include "Common/Logging/Log.h"
#include "Common/Thread.h"
#include "Common/VR/OpenXRInputState.h"
#include "VideoBackends/Vulkan/VulkanContext.h"
#include "VideoBackends/Vulkan/VulkanOverlay.h"
#include "VideoCommon/VR/FrameUI/VrUi.h"
#include "VideoCommon/VR/OpenXRManager.h"
#include "VideoCommon/VideoBackendBase.h"
#include "VideoCommon/VideoConfig.h"
#include "Core/Config/GraphicsSettings.h"

namespace VR::Home
{
namespace
{
using namespace std::chrono_literals;

// Meta's runtime drops frames with more layers (OpenXRManager caps it too).
constexpr uint32_t MAX_LAYERS = 16;

template <typename T>
T GetXRFunction(XrInstance instance, const char* name)
{
  PFN_xrVoidFunction function = nullptr;
  if (XR_FAILED(xrGetInstanceProcAddr(instance, name, &function)))
    return nullptr;
  return reinterpret_cast<T>(function);
}

std::vector<std::string> SplitList(const std::string& list)
{
  std::vector<std::string> items;
  std::istringstream stream(list);
  std::string item;
  while (stream >> item)
    items.push_back(std::move(item));
  return items;
}

class Session
{
public:
  explicit Session(std::function<void()> host_tick) : m_host_tick(std::move(host_tick)) {}
  ~Session() { Cleanup(); }

  void Run();
  void RequestStop() { m_stop.store(true, std::memory_order_release); }
  std::string failure;

private:
  bool InitializeOpenXR();
  bool InitializeVulkan();
  bool CreateXRSession();
  bool RunFrame();
  void Cleanup();
  void HostThread();

  std::atomic<bool> m_stop{false};
  std::function<void()> m_host_tick;
  std::unique_ptr<OpenXRManager> m_manager;
  std::unique_ptr<UI::VrUi> m_ui;
  bool m_vulkan_loaded = false;
  // The device goes back to the video backend for the next VR game instead of being destroyed.
  bool m_kept_device = false;
  BackendInfo m_previous_backend_info;
  bool m_backend_info_saved = false;
  std::mutex m_queue_mutex;
  std::thread m_host_thread;
};

bool Session::InitializeOpenXR()
{
  m_manager = std::make_unique<OpenXRManager>();
  std::vector<const char*> extensions{XR_KHR_VULKAN_ENABLE_EXTENSION_NAME
#ifdef ANDROID
                                      ,
                                      XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME
#endif
  };
  const auto controllers = OpenXRManager::GetAvailableControllerExtensions();
  extensions.insert(extensions.end(), controllers.begin(), controllers.end());
  return m_manager->CreateInstance(extensions) && m_manager->InitializeSystem() &&
         m_manager->EnumerateViewConfigurations();
}

bool Session::InitializeVulkan()
{
  const XrInstance instance = m_manager->GetInstance();
  const XrSystemId system = m_manager->GetSystemId();
  const auto get_requirements = GetXRFunction<PFN_xrGetVulkanGraphicsRequirementsKHR>(
      instance, "xrGetVulkanGraphicsRequirementsKHR");
  const auto get_instance_extensions = GetXRFunction<PFN_xrGetVulkanInstanceExtensionsKHR>(
      instance, "xrGetVulkanInstanceExtensionsKHR");
  const auto get_device_extensions =
      GetXRFunction<PFN_xrGetVulkanDeviceExtensionsKHR>(instance, "xrGetVulkanDeviceExtensionsKHR");
  const auto get_device =
      GetXRFunction<PFN_xrGetVulkanGraphicsDeviceKHR>(instance, "xrGetVulkanGraphicsDeviceKHR");
  if (!get_requirements || !get_instance_extensions || !get_device_extensions || !get_device)
    return false;

  XrGraphicsRequirementsVulkanKHR requirements{XR_TYPE_GRAPHICS_REQUIREMENTS_VULKAN_KHR};
  if (XR_FAILED(get_requirements(instance, system, &requirements)))
    return false;
  const auto query = [instance, system](auto function, std::vector<std::string>* out) {
    uint32_t length = 0;
    if (XR_FAILED(function(instance, system, 0, &length, nullptr)))
      return false;
    if (length == 0)
      return true;
    std::string text(length, '\0');
    if (XR_FAILED(function(instance, system, length, &length, text.data())))
      return false;
    // The count includes the closing NUL: it must not become a name of its own.
    text.resize(std::strlen(text.c_str()));
    *out = SplitList(text);
    return true;
  };
  std::vector<std::string> instance_extensions, device_extensions;
  if (!query(get_instance_extensions, &instance_extensions) ||
      !query(get_device_extensions, &device_extensions))
  {
    return false;
  }
  const uint32_t min_version =
      VK_MAKE_API_VERSION(0, XR_VERSION_MAJOR(requirements.minApiVersionSupported),
                          XR_VERSION_MINOR(requirements.minApiVersionSupported),
                          XR_VERSION_PATCH(requirements.minApiVersionSupported));
  const uint32_t reported_max =
      VK_MAKE_API_VERSION(0, XR_VERSION_MAJOR(requirements.maxApiVersionSupported),
                          XR_VERSION_MINOR(requirements.maxApiVersionSupported),
                          XR_VERSION_PATCH(requirements.maxApiVersionSupported));
  const uint32_t max_version = reported_max > VK_API_VERSION_1_0 ? reported_max : 0;

  if (!Vulkan::LoadVulkanLibrary())
    return false;
  m_vulkan_loaded = true;

#ifndef ANDROID
  // The device the last VR game left (or the last home): SteamVR's compositor may still use its
  // memory, so it is never destroyed while it suits this runtime.
  if (std::unique_ptr<Vulkan::VulkanContext> kept = Vulkan::TakePersistedVRContext())
  {
    const bool suits = std::ranges::all_of(device_extensions, [&kept](const std::string& name) {
      return kept->SupportsDeviceExtension(name.c_str());
    });
    VkPhysicalDevice runtime_device = VK_NULL_HANDLE;
    if (suits && Vulkan::LoadVulkanInstanceFunctions(kept->GetVulkanInstance()) &&
        Vulkan::LoadVulkanDeviceFunctions(kept->GetDevice()) &&
        XR_SUCCEEDED(get_device(instance, system, kept->GetVulkanInstance(), &runtime_device)) &&
        runtime_device == kept->GetPhysicalDevice())
    {
      m_previous_backend_info = g_backend_info;
      m_backend_info_saved = true;
      Vulkan::VulkanContext::PopulateBackendInfo(&g_backend_info);
      Vulkan::g_vulkan_context = std::move(kept);
      m_kept_device = true;
      INFO_LOG_FMT(OPENXR, "VR home: using the Vulkan device kept between VR games");
      return true;
    }
    WARN_LOG_FMT(OPENXR, "VR home: the kept Vulkan device does not suit this runtime; a new one");
    kept.reset();
    Vulkan::KeepVulkanLibraryLoaded(false);
    if (!Vulkan::LoadVulkanLibrary())
      return false;
  }
#endif
  uint32_t api_version = 0;
  VkInstance vk_instance = Vulkan::VulkanContext::CreateVulkanInstance(
      WindowSystemType::Headless, false, false, &api_version, instance_extensions, max_version);
  if (vk_instance == VK_NULL_HANDLE)
    return false;
  VkPhysicalDevice physical_device = VK_NULL_HANDLE;
  if (!Vulkan::LoadVulkanInstanceFunctions(vk_instance) || api_version < min_version ||
      XR_FAILED(get_device(instance, system, vk_instance, &physical_device)) ||
      physical_device == VK_NULL_HANDLE)
  {
    vkDestroyInstance(vk_instance, nullptr);
    return false;
  }

  m_previous_backend_info = g_backend_info;
  m_backend_info_saved = true;
  Vulkan::VulkanContext::PopulateBackendInfo(&g_backend_info);
  // The overlays (VulkanOverlay.cpp) use the global context: no game runs, so it is the home's.
#ifdef ANDROID
  constexpr bool shading_rate_foveation = false;
#else
  // As a VR game makes it (VKMain.cpp), so the game can take it over.
  const bool shading_rate_foveation =
      Config::Get(Config::GFX_VR_FOVEATION_LEVEL) > Config::GFX_VR_FOVEATION_LEVEL_OFF &&
      m_manager->SystemHasEyeGaze();
  m_kept_device = true;
#endif
  Vulkan::g_vulkan_context = Vulkan::VulkanContext::Create(
      vk_instance, physical_device, VK_NULL_HANDLE, false, false, api_version, device_extensions,
      shading_rate_foveation);
  return Vulkan::g_vulkan_context != nullptr;
}

bool Session::CreateXRSession()
{
  XrGraphicsBindingVulkanKHR binding{XR_TYPE_GRAPHICS_BINDING_VULKAN_KHR};
  binding.instance = Vulkan::g_vulkan_context->GetVulkanInstance();
  binding.physicalDevice = Vulkan::g_vulkan_context->GetPhysicalDevice();
  binding.device = Vulkan::g_vulkan_context->GetDevice();
  binding.queueFamilyIndex = Vulkan::g_vulkan_context->GetGraphicsQueueFamilyIndex();
  binding.queueIndex = 0;

  XrSessionCreateInfo info{XR_TYPE_SESSION_CREATE_INFO};
  info.next = &binding;
  info.systemId = m_manager->GetSystemId();
  XrSession session = XR_NULL_HANDLE;
  const XrResult result = xrCreateSession(m_manager->GetInstance(), &info, &session);
  if (XR_FAILED(result))
  {
    ERROR_LOG_FMT(OPENXR, "VR home: xrCreateSession failed ({})", static_cast<int>(result));
    return false;
  }
  m_manager->SetSession(session);
  return m_manager->CreateReferenceSpace();
}

bool Session::RunFrame()
{
  if (!m_manager->WaitFrame())
    return false;
  // The runtime may use the queue in xrBeginFrame and xrEndFrame; the overlays' uploads too.
  {
    std::unique_lock lock(m_queue_mutex);
    if (!m_manager->BeginFrame())
      return false;
  }
  const bool render = m_manager->ShouldRender();
  if (render)
    m_manager->LocateViews();

  // The controllers as WaitFrame read them (ControllerScheme.h applied), the head between the eyes.
  UI::Controllers controllers = Common::VR::OpenXRInputState::GetSnapshot().controllers;
  UI::VrUi::Frame frame;
  frame.time_ns = m_manager->GetPredictedDisplayTime();
  const auto& eyes = m_manager->GetEyeViews();
  const XrQuaternionf& q = eyes[0].pose.orientation;
  if (q.x != 0.0f || q.y != 0.0f || q.z != 0.0f || q.w != 0.0f)
  {
    frame.head_valid = true;
    frame.head = {{q.x, q.y, q.z, q.w},
                  {(eyes[0].pose.position.x + eyes[1].pose.position.x) * 0.5f,
                   (eyes[0].pose.position.y + eyes[1].pose.position.y) * 0.5f,
                   (eyes[0].pose.position.z + eyes[1].pose.position.z) * 0.5f}};
  }
  m_ui->Update(frame, &controllers);

  std::vector<XrCompositionLayerBaseHeader*> layers;
  if (render)
    m_ui->BuildLayers(m_manager->GetReferenceSpace(), 0, &layers);
  std::unique_lock lock(m_queue_mutex);
  return m_manager->EndFrame(layers);
}

// The jobs the menu queues (GamesHost and the rest), as the window's thread does in a game.
void Session::HostThread()
{
  Common::SetCurrentThreadName("VR home host");
  while (!m_stop.load(std::memory_order_acquire))
  {
    m_host_tick();
    std::this_thread::sleep_for(15ms);
  }
}

void Session::Run()
{
  Common::SetCurrentThreadName("VR home");
  Common::VR::OpenXRInputState::Reset();
  if (!InitializeOpenXR())
  {
    failure = "OpenXR runtime initialization failed";
    return;
  }
  if (!InitializeVulkan())
  {
    failure = "Vulkan initialization or runtime GPU selection failed";
    return;
  }
  if (!CreateXRSession())
  {
    failure = "OpenXR session creation failed";
    return;
  }

  const uint32_t layers = std::min(m_manager->GetMaxLayerCount(), MAX_LAYERS);
  const XrSession session = m_manager->GetSession();
  m_ui = std::make_unique<UI::VrUi>(
      m_manager.get(),
      [this, session](u32 width, u32 height) {
        return Vulkan::CreateVulkanOverlay(session, width, height, [this] {
          return std::unique_lock<std::mutex>(m_queue_mutex);
        });
      },
      layers);
  m_ui->SetHome(true);
#ifdef ANDROID
  // No game to switch to Flat.
  m_ui->SetVrFlatChord(false);
#else
  // The chord chooses Flat: the window goes back to SteamVR's theater (DolphinQt/VRHomeDriver).
  m_ui->SetVrFlatChord(true);
#endif
  m_manager->SetMenuAlwaysOpen(true);
  m_host_thread = std::thread(&Session::HostThread, this);

  bool was_running = false;
  while (!m_stop.load(std::memory_order_acquire))
  {
    if (!m_manager->PollEvents())
    {
      failure = "OpenXR session lost";
      break;
    }
    if (!m_manager->IsSessionRunning())
    {
      // Stopped by the runtime after it ran: the activity goes away.
      if (was_running)
        break;
      std::this_thread::sleep_for(10ms);
      continue;
    }
    was_running = true;
    if (!RunFrame())
    {
      failure = "OpenXR frame failed";
      break;
    }
  }
}

void Session::Cleanup()
{
  m_stop.store(true, std::memory_order_release);
  if (m_host_thread.joinable())
  {
    m_host_thread.join();
    // What the menu queued last runs now, not in the game that comes next.
    m_host_tick();
  }
  if (Vulkan::g_vulkan_context)
    vkDeviceWaitIdle(Vulkan::g_vulkan_context->GetDevice());
  // The overlays' swapchains go before the session.
  if (m_ui)
    m_ui->SetHome(false);
  m_ui.reset();
  m_manager.reset();
#ifndef ANDROID
  if (m_kept_device && Vulkan::g_vulkan_context)
  {
    Vulkan::KeepVulkanLibraryLoaded(true);
    Vulkan::PersistVRContext(std::move(Vulkan::g_vulkan_context));
    m_vulkan_loaded = false;
  }
  m_kept_device = false;
#endif
  Vulkan::g_vulkan_context.reset();
  if (m_vulkan_loaded)
  {
    Vulkan::UnloadVulkanLibrary();
    m_vulkan_loaded = false;
  }
  if (m_backend_info_saved)
  {
    g_backend_info = std::move(m_previous_backend_info);
    m_backend_info_saved = false;
  }
  Common::VR::OpenXRInputState::Reset();
}

std::mutex s_mutex;
std::unique_ptr<Session> s_session;
std::thread s_thread;
std::atomic<bool> s_running{false};
std::string s_failure;
}  // namespace

bool Start(std::function<void()> host_tick)
{
  std::lock_guard lock(s_mutex);
  if (s_thread.joinable())
    return false;
  s_failure.clear();
  s_session = std::make_unique<Session>(std::move(host_tick));
  s_running = true;
  s_thread = std::thread([session = s_session.get()] {
    session->Run();
    {
      std::lock_guard failure_lock(s_mutex);
      s_failure = session->failure;
    }
    if (!session->failure.empty())
      ERROR_LOG_FMT(OPENXR, "VR home: {}", session->failure);
    s_running = false;
  });
  return true;
}

void Stop()
{
  std::unique_lock lock(s_mutex);
  if (!s_thread.joinable())
    return;
  s_session->RequestStop();
  std::thread thread = std::move(s_thread);
  lock.unlock();
  thread.join();
  lock.lock();
  s_session.reset();
}

bool IsRunning()
{
  return s_running.load();
}

std::string GetFailure()
{
  std::lock_guard lock(s_mutex);
  return s_failure;
}
}  // namespace VR::Home

#endif
