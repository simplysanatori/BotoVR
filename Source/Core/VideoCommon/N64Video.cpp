// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "VideoCommon/N64Video.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>

#include "Common/CommonTypes.h"
#include "Common/Logging/Log.h"
#include "Common/MsgHandler.h"
#include "Common/Timer.h"
#include "Core/System.h"
#include "VideoCommon/AbstractGfx.h"
#include "VideoCommon/AbstractTexture.h"
#include "VideoCommon/AsyncRequests.h"
#include "VideoCommon/Fifo.h"
#include "VideoCommon/FramebufferManager.h"
#include "VideoCommon/GeometryShaderManager.h"
#include "VideoCommon/N64Picture.h"
#include "VideoCommon/Present.h"
#include "VideoCommon/TextureCacheBase.h"
#include "VideoCommon/VideoConfig.h"
#ifdef ENABLE_VR
#include "VideoCommon/VR/FrameUI/ScreenPlacement.h"
#include "VideoCommon/VR/OpenXRManager.h"
#endif

namespace N64Video
{
namespace
{
constexpr u32 NATIVE_HEIGHT = 480;
constexpr float NATIVE_ASPECT = 4.0f / 3.0f;
// World Scale 1 is this many of the game's units a metre: the N64's games count in centimetres, or
// near it.
constexpr float UNITS_PER_METRE = 100.0f;
// What one of Convergence is in Virtual Screen, in times the distance of the nearest things in the
// picture. The default, 20, puts the screen twice as far away as those: they come out of it as much
// as the farthest things are behind it.
constexpr float NEAREST_PER_CONVERGENCE = 0.1f;
// Without a new picture the menus and messages are still drawn this often.
constexpr u64 IDLE_PRESENT_US = 33'000;
constexpr auto REFRESH_TIMEOUT = std::chrono::milliseconds(100);

std::atomic<bool> s_running{false};
std::atomic<bool> s_immersive{false};
std::atomic<bool> s_refresh{false};
std::atomic<u64> s_last_present_us{0};
std::atomic<float> s_aspect{NATIVE_ASPECT};

// Between RT64's threads and the video thread.
std::mutex s_mutex;
std::condition_variable s_changed;
BotoN64View s_view{};
u64 s_view_serial = 0;
u64 s_view_taken = 0;
std::optional<BotoN64Picture> s_picture;  // the newest one, until the video thread takes it
u64 s_pictures = 0;
std::optional<u64> s_copying;

// The CPU thread's: made by Connect(), used by the video thread until Disconnect().
std::unique_ptr<Device> s_device;
BotoN64Video s_callbacks{};

// The video thread's.
struct Shown
{
  std::shared_ptr<TCacheEntry> picture;
  std::shared_ptr<AbstractTexture> hud;
  bool hud_changed = false;
  u64 next_cookie = 0;
#ifdef ENABLE_VR
  // The head poses the last views were made of, by cookie.
  std::array<std::array<VR::XREyeView, 2>, 16> poses{};
#endif
};
Shown s_shown;

void WakeVideoThread()
{
  Core::System::GetInstance().GetFifo().WakeGpuLoop();
}

bool IsPresentDue()
{
  return Common::Timer::NowUs() - s_last_present_us.load(std::memory_order_relaxed) >=
         IDLE_PRESENT_US;
}

int BeginFrame(void*, BotoN64View* view)
{
  std::unique_lock lock(s_mutex);
  if (s_view.stereo != BOTO_N64_EYES)
  {
    // RT64 waits for the game by itself.
    if (IsPresentDue())
      WakeVideoThread();
  }
  else if (!s_changed.wait_for(lock, REFRESH_TIMEOUT, [] {
             return !s_running.load(std::memory_order_acquire) || s_view_serial != s_view_taken;
           }))
  {
    return 0;
  }
  if (!s_running.load(std::memory_order_acquire) || s_view.height == 0)
    return 0;
  s_view_taken = s_view_serial;
  *view = s_view;
  return 1;
}

void OnPicture(void*, const BotoN64Picture* picture)
{
  std::unique_lock lock(s_mutex);
  if (!picture)
  {
    // The images go away once this returns.
    s_picture.reset();
    s_changed.wait(lock, [] { return !s_copying; });
    return;
  }

  // The HUD comes only when it changes: one that was not taken yet stays in its set of images.
  const std::optional<BotoN64Picture> skipped = std::exchange(s_picture, *picture);
  if (skipped && skipped->hud && !picture->hud && picture->hud_visible)
  {
    s_picture->hud = skipped->hud;
    s_picture->hud_width = skipped->hud_width;
    s_picture->hud_height = skipped->hud_height;
  }
  ++s_pictures;
  WakeVideoThread();
  // The one being copied stays as it is until the third after it.
  s_changed.wait(lock, [] { return !s_copying || s_pictures < *s_copying + 2; });
}

bool IsImmersive()
{
#ifdef ENABLE_VR
  return g_ActiveConfig.stereo_mode == StereoMode::OpenXR && VR::g_openxr &&
         VR::g_openxr->GetSwapchain();
#else
  return false;
#endif
}

#ifdef ENABLE_VR
// Of a rotation matrix (row-major; its columns are the turned axes): x y z w.
std::array<float, 4> ToQuaternion(const std::array<std::array<float, 3>, 3>& m)
{
  // From the largest of the four, so that nothing is divided by a small number.
  const std::array<float, 4> squares{
      1 + m[0][0] - m[1][1] - m[2][2], 1 - m[0][0] + m[1][1] - m[2][2],
      1 - m[0][0] - m[1][1] + m[2][2], 1 + m[0][0] + m[1][1] + m[2][2]};
  const auto largest = std::max_element(squares.begin(), squares.end()) - squares.begin();
  const float twice = std::sqrt(squares[largest]);
  const float scale = 0.5f / twice;
  const float xy = m[1][0] + m[0][1], xz = m[0][2] + m[2][0], yz = m[2][1] + m[1][2];
  const float xw = m[2][1] - m[1][2], yw = m[0][2] - m[2][0], zw = m[1][0] - m[0][1];
  std::array<float, 4> q{};
  switch (largest)
  {
  case 0:
    q = {0.0f, xy, xz, xw};
    break;
  case 1:
    q = {xy, 0.0f, yz, yw};
    break;
  case 2:
    q = {xz, yz, 0.0f, zw};
    break;
  default:
    q = {xw, yw, zw, 0.0f};
    break;
  }
  for (float& part : q)
    part *= scale;
  q[largest] = 0.5f * twice;
  return q;
}

// The eyes as Immersive has them for a GameCube game, in the terms of the N64 library.
bool FillEyes(BotoN64View* view)
{
  auto& xr = *VR::g_openxr;
  if (!xr.IsSessionRunning() || !xr.ShouldRender() || !xr.LocateViews())
    return false;
  xr.RecordRenderedEyeViews();

  view->cookie = s_shown.next_cookie++;
  s_shown.poses[view->cookie % s_shown.poses.size()] = xr.GetSubmittedEyeViews();
  view->width = xr.GetSwapchain()->GetEyeWidth();
  view->height = xr.GetSwapchain()->GetEyeHeight();
  view->units_per_metre = UNITS_PER_METRE * g_ActiveConfig.vr_units_per_meter;

  const auto rigs = xr.GetEyeRigs(view->units_per_metre);
  for (std::size_t eye = 0; eye < rigs.size(); ++eye)
  {
    const auto& rig = rigs[eye];
    BotoN64Eye& out = view->eyes[eye];
    for (std::size_t i = 0; i < 3; ++i)
      out.offset[i] = rig.e[i] / view->units_per_metre;
    std::ranges::copy(ToQuaternion(rig.m), out.rotation);
    out.left = std::tan(rig.fov.angleLeft);
    out.right = std::tan(rig.fov.angleRight);
    out.up = std::tan(rig.fov.angleUp);
    out.down = std::tan(rig.fov.angleDown);
  }
  return true;
}

// Stereoscopic 3D as GeometryShaderManager has it for a GameCube game, without Window Parallax.
void FillScreen(BotoN64View* view)
{
  const VR::UI::EyeShifts shifts = VR::UI::ScreenEyeShifts(
      g_ActiveConfig.vr_screen_depth, GeometryShaderManager::GetNaturalScreenShift(), 0.0f,
      g_ActiveConfig.bStereoSwapEyes);
  if (shifts == VR::UI::EyeShifts{})
    return;
  view->stereo = BOTO_N64_SCREEN;
  view->screen_shift[0] = shifts.left;
  view->screen_shift[1] = shifts.right;
  view->screen_distance = g_ActiveConfig.stereo_convergence * NEAREST_PER_CONVERGENCE;
  view->units_per_metre = UNITS_PER_METRE;
}

// The HUD on a panel of its own, where Immersive has its virtual screen.
void ShowHud(bool visible)
{
  if (!visible || !s_shown.hud)
  {
    VR::g_openxr->SetHudPanel(XR_NULL_HANDLE);
    return;
  }
  constexpr auto HUD = VR::IOpenXRSwapchain::Panel::Hud;
  VR::IOpenXRSwapchain* const swapchain = VR::g_openxr->GetSwapchain();
  if (s_shown.hud_changed && swapchain->CopyToPanel(HUD, s_shown.hud.get()))
    s_shown.hud_changed = false;
  const float height = g_ActiveConfig.vr_screen_size;
  VR::g_openxr->SetHudPanel(swapchain->GetPanelSwapchain(HUD),
                            {static_cast<int32_t>(s_shown.hud->GetWidth()),
                             static_cast<int32_t>(s_shown.hud->GetHeight())},
                            {height * 4.0f / 3.0f, height});
}
#endif

void UpdateView()
{
  BotoN64View view{};
  const bool immersive = IsImmersive();
  if (immersive)
  {
#ifdef ENABLE_VR
    view.stereo = BOTO_N64_EYES;
    if (!FillEyes(&view))
      return;
#endif
  }
  else
  {
    view.height = NATIVE_HEIGHT * g_framebuffer_manager->GetEFBScale();
    view.width = view.height * 4 / 3;
#ifdef ENABLE_VR
    if (g_ActiveConfig.StereoscopicEyes())
      FillScreen(&view);
#endif
  }

  const std::lock_guard lock(s_mutex);
  s_view = view;
  ++s_view_serial;
  s_changed.notify_all();
}

// RT64's images into Boto's own textures. False: there is nothing new.
bool TakePicture(BotoN64Picture* picture, bool immersive)
{
  {
    const std::lock_guard lock(s_mutex);
    if (!s_picture)
      return false;
    *picture = *std::exchange(s_picture, std::nullopt);
    // Immersive was just left: an eye's view is no picture for a screen.
    if (picture->stereo == BOTO_N64_EYES && !immersive)
      return false;
    s_copying = s_pictures;
  }

  // Immersive puts a frame with one layer on a panel. Side by Side and the headset's 3D screen show
  // a layer to each eye, whatever is in it.
  const bool both_eyes =
      immersive ? picture->stereo == BOTO_N64_EYES : g_ActiveConfig.stereo_mode != StereoMode::Off;
  const TextureConfig config(picture->width, picture->height, 1, both_eyes ? 2 : 1, 1,
                             AbstractTextureFormat::RGBA8, 0, AbstractTextureType::Texture_2DArray);
  if (!s_shown.picture || s_shown.picture->texture->GetConfig() != config)
  {
    s_shown.picture =
        std::make_shared<TCacheEntry>(g_gfx->CreateTexture(config, "N64 picture"), nullptr);
  }
  if (picture->hud)
  {
    const TextureConfig hud_config(picture->hud_width, picture->hud_height, 1, 1, 1,
                                   AbstractTextureFormat::RGBA8, 0,
                                   AbstractTextureType::Texture_2DArray);
    if (!s_shown.hud || s_shown.hud->GetConfig() != hud_config)
      s_shown.hud = g_gfx->CreateTexture(hud_config, "N64 HUD");
    s_shown.hud_changed = true;
  }
  s_device->Copy(*picture, s_shown.picture->texture.get(), s_shown.hud.get());

  const std::lock_guard lock(s_mutex);
  s_copying.reset();
  s_changed.notify_all();
  return true;
}
}  // namespace

bool IsRunning()
{
  return s_running.load(std::memory_order_acquire);
}

bool WantsEveryRefresh()
{
  return IsRunning() && s_immersive.load(std::memory_order_acquire);
}

void OnRefresh()
{
  if (!WantsEveryRefresh())
    return;
  s_refresh.store(true, std::memory_order_release);
  WakeVideoThread();
}

void SetAspect(float aspect)
{
  s_aspect.store(aspect > 0.0f ? aspect : NATIVE_ASPECT, std::memory_order_relaxed);
}

void OnFrame()
{
  if (IsRunning() && IsPresentDue())
    WakeVideoThread();
}

void RunOnVideoThread()
{
  if (!IsRunning())
    return;

#ifdef ENABLE_VR
  const bool paced = VR::g_openxr && VR::g_openxr->IsFrameThreadActive();
#else
  constexpr bool paced = false;
#endif
  // The eyes' pose first: RT64 waits for it, and the picture there is now was drawn with an older
  // one.
  const bool immersive = IsImmersive();
  s_immersive.store(immersive, std::memory_order_release);
  const bool refresh = s_refresh.exchange(false, std::memory_order_acq_rel);
  if (refresh || !immersive)
    UpdateView();

  const int width =
      static_cast<int>(std::lround(NATIVE_HEIGHT * s_aspect.load(std::memory_order_relaxed)));
  BotoN64Picture picture;
  if (TakePicture(&picture, immersive))
  {
    const bool both_eyes = picture.stereo == BOTO_N64_EYES;
    const bool hud = both_eyes && picture.hud_visible;
#ifdef ENABLE_VR
    if (immersive)
    {
      if (both_eyes)
        VR::g_openxr->SetPresentEyeViews(s_shown.poses[picture.cookie % s_shown.poses.size()]);
      ShowHud(hud);
    }
#endif
    g_presenter->ShowLibraryPicture(s_shown.picture, hud ? s_shown.hud : nullptr, width,
                                    NATIVE_HEIGHT);
  }
  else if (IsPresentDue())
  {
    g_presenter->ShowLibraryPicture(nullptr, nullptr, width, NATIVE_HEIGHT);
  }
  else
  {
    return;
  }
  s_last_present_us.store(Common::Timer::NowUs(), std::memory_order_relaxed);

  // The end of a frame, which a GameCube game's command stream says.
  CheckForConfigChanges();

  // Without the pacing thread the present itself waited for the refresh.
  if (immersive && !paced)
    UpdateView();
}

Connection Connect()
{
  s_device = g_gfx->CreateN64Device();
  if (!s_device || !s_device->GetVulkan())
  {
    Connection connection;
    connection.error = Common::GetStringT("This graphics card or its driver can't run N64 games.");
    return connection;
  }

  SetAspect(0.0f);
  s_view = {};
  s_view_serial = s_view_taken = 0;
  s_picture.reset();
  s_pictures = 0;
  s_copying.reset();
  s_callbacks = {nullptr, BeginFrame, OnPicture};
  s_running.store(true, std::memory_order_release);
  WakeVideoThread();

  Connection connection;
  connection.vulkan = s_device->GetVulkan();
  connection.video = &s_callbacks;
  return connection;
}

void Disconnect()
{
  if (s_running.exchange(false, std::memory_order_acq_rel))
  {
    // The textures belong to the video thread. The presenter keeps the last picture.
    AsyncRequests::GetInstance()->PushBlockingEvent([] {
#ifdef ENABLE_VR
      if (VR::g_openxr)
        VR::g_openxr->SetHudPanel(XR_NULL_HANDLE);
#endif
      s_shown = {};
    });
  }
  s_immersive.store(false, std::memory_order_release);
  s_device.reset();
}
}  // namespace N64Video
