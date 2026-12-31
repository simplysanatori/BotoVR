// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "VideoCommon/WiiUVideo.h"

#include <algorithm>
#include <array>
#include <atomic>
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
#include "Core/HW/WiiUPad.h"
#include "Core/System.h"
#include "VideoCommon/AbstractFramebuffer.h"
#include "VideoCommon/AbstractGfx.h"
#include "VideoCommon/AbstractTexture.h"
#include "VideoCommon/AbstractPipeline.h"
#include "VideoCommon/AbstractShader.h"
#include "VideoCommon/AsyncRequests.h"
#include "VideoCommon/Fifo.h"
#include "VideoCommon/FramebufferShaderGen.h"
#include "VideoCommon/Present.h"
#include "VideoCommon/RenderState.h"
#include "VideoCommon/ShaderCache.h"
#include "VideoCommon/TextureCacheBase.h"
#include "VideoCommon/VertexManagerBase.h"
#include "VideoCommon/VideoConfig.h"
#include "VideoCommon/WiiUPicture.h"
#ifdef ENABLE_VR
#include "VideoCommon/GeometryShaderManager.h"
#include "VideoCommon/VR/FrameUI/ScreenPlacement.h"
#include "VideoCommon/VR/OpenXRManager.h"
#include "VideoCommon/VR/eye_foveation.h"
#endif

namespace WiiUVideo
{
namespace
{
// Most games draw the TV in 1280x720, and a few in 1920x1080. The GamePad's is the panel's own size.
constexpr int NATIVE_WIDTH = 1280, NATIVE_HEIGHT = 720;
constexpr u32 TV_WIDTH = 1920, TV_HEIGHT = 1080;
constexpr u32 GAMEPAD_WIDTH = 854, GAMEPAD_HEIGHT = 480;
// Without a new picture the menus and messages are still drawn this often.
constexpr u64 IDLE_PRESENT_US = 33'000;
// A new picture on the second screen alone waits this long for the main one's, so that a window
// with VSync does not show each frame twice.
constexpr u64 SECOND_PRESENT_US = 20'000;
// Between the screens in the window, for each step of Screen Gap: this part of its height.
constexpr float WINDOW_GAP = 1.0f / 400.0f;
// What one of Convergence is, in times the distance of the nearest things in the picture (as an N64
// game's, N64Video.cpp).
constexpr float NEAREST_PER_CONVERGENCE = 0.1f;

std::atomic<bool> s_running{false};

// Between the library's thread and the video thread.
struct Screen
{
  std::optional<BotoWiiUPicture> newest;  // until the video thread takes it
  u64 pictures = 0;
  std::optional<u64> copying;  // the number of the picture
};
std::mutex s_mutex;
std::condition_variable s_changed;
std::array<Screen, 2> s_screens;
Stereo s_stereo;
BotoWiiUFoveation s_foveation;

// The CPU thread's: made by Connect(), used by the video thread until Disconnect().
std::unique_ptr<Device> s_device;
BotoWiiUVideo s_callbacks{};

// The video thread's.
// By the library's index.
struct Shown
{
  std::shared_ptr<TCacheEntry> picture;
  bool is_new = false;
};
std::array<Shown, 2> s_shown;
bool s_swapped = false;  // the GamePad's is the main one
bool s_panel_waits = false;
// These two the CPU thread reads as well.
std::atomic<bool> s_second_waits{false};
std::atomic<u64> s_last_present_us{0};

// The window's mouse.
struct Mouse
{
  MathUtil::Rectangle<int> gamepad;
  float x = 0, y = 0;
  bool down = false;
  bool touching = false;
};
std::mutex s_mouse_mutex;
Mouse s_mouse;

// s_mouse_mutex is held.
void UpdateTouch()
{
  std::optional<std::array<float, 2>> point;
  if (s_mouse.touching)
  {
    const MathUtil::Rectangle<int>& area = s_mouse.gamepad;
    point = {std::clamp((s_mouse.x - area.left) / area.GetWidth(), 0.0f, 1.0f),
             std::clamp((s_mouse.y - area.top) / area.GetHeight(), 0.0f, 1.0f)};
  }
  WiiUPads::SetTouch(WiiUPads::TouchFrom::Mouse, point);
}

void WakeVideoThread()
{
  Core::System::GetInstance().GetFifo().WakeGpuLoop();
}

// There is something to draw without a new picture on the main screen.
bool IsPresentDue()
{
  const u64 waits = s_second_waits.load(std::memory_order_relaxed) ? SECOND_PRESENT_US :
                                                                     IDLE_PRESENT_US;
  return Common::Timer::NowUs() - s_last_present_us.load(std::memory_order_relaxed) >= waits;
}

void OnPicture(void*, const BotoWiiUPicture* picture)
{
  std::unique_lock lock(s_mutex);
  Screen& screen = s_screens[picture->screen];
  if (!picture->image)
  {
    // The images go away once this returns.
    screen.newest.reset();
    s_changed.wait(lock, [&] { return !screen.copying; });
    return;
  }
  screen.newest = *picture;
  ++screen.pictures;
  WakeVideoThread();
  // The one being copied stays as it is until the second after it.
  s_changed.wait(lock, [&] { return !screen.copying || screen.pictures < *screen.copying + 2; });
}

std::optional<BotoWiiUPicture> Take(int index)
{
  const std::lock_guard lock(s_mutex);
  Screen& screen = s_screens[index];
  std::optional<BotoWiiUPicture> picture = std::exchange(screen.newest, std::nullopt);
  if (picture)
    screen.copying = screen.pictures;
  return picture;
}

// Video thread, for each picture: also the headset's screen may have another size now.
void UpdateStereo()
{
  BotoWiiU3D view{.mode = BOTO_WIIU_3D_OFF};
#ifdef ENABLE_VR
  if (g_ActiveConfig.StereoscopicEyes() && g_ActiveConfig.vr_3d_conversion != VR3DConversion::Off)
  {
    const VR::UI::EyeShifts shifts = VR::UI::ScreenEyeShifts(
        g_ActiveConfig.vr_screen_depth, GeometryShaderManager::GetNaturalScreenShift(), 0.0f,
        g_ActiveConfig.bStereoSwapEyes);
    if (shifts != VR::UI::EyeShifts{})
    {
      view = {.mode = g_ActiveConfig.vr_3d_conversion == VR3DConversion::ZBuffer ?
                          BOTO_WIIU_3D_DEPTH :
                          BOTO_WIIU_3D_GEOMETRY,
              .shift = {shifts.left, shifts.right},
              .distance = g_ActiveConfig.stereo_convergence * NEAREST_PER_CONVERGENCE};
    }
  }
#endif
  const std::lock_guard lock(s_mutex);
  const BotoWiiU3D& old = s_stereo.view;
  if (s_stereo.serial != 0 && view.mode == old.mode && view.shift[0] == old.shift[0] &&
      view.shift[1] == old.shift[1] && view.distance == old.distance)
  {
    return;
  }
  s_stereo.view = view;
  ++s_stereo.serial;
  INFO_LOG_FMT(VIDEO, "Wii U: 3D mode {}, shift {:.4f} and {:.4f}, distance {:.2f}", view.mode,
               view.shift[0], view.shift[1], view.distance);
}

TextureConfig GetConfig(const BotoWiiUPicture& picture, u32 layers)
{
  return TextureConfig(picture.width, picture.height, 1, layers, 1, AbstractTextureFormat::RGBA8, 0,
                       AbstractTextureType::Texture_2DArray);
}

// The library's images into Boto's own textures.
void TakePictures()
{
  bool any = false;
  for (int i = 0; i < 2; ++i)
  {
    // Nobody sees a hidden one: its newest stays with the library until it is shown.
    const int second = s_swapped ? BOTO_WIIU_TV : BOTO_WIIU_GAMEPAD;
    if (i == second && s_shown[i].picture && g_ActiveConfig.vr_hide_secondary_screen &&
        g_ActiveConfig.vr_swap_screens == s_swapped)
    {
      continue;
    }
    const std::optional<BotoWiiUPicture> picture = Take(i);
    if (!picture)
      continue;
    // Side by Side and the headset's 3D screen show a layer to each eye.
    const bool both_eyes = g_ActiveConfig.stereo_mode != StereoMode::Off &&
                           g_ActiveConfig.stereo_mode != StereoMode::OpenXR;
    const TextureConfig config = GetConfig(*picture, both_eyes ? 2 : 1);
    Shown& shown = s_shown[i];
    if (!shown.picture || shown.picture->texture->GetConfig() != config)
    {
      shown.picture = std::make_shared<TCacheEntry>(
          g_gfx->CreateTexture(config, i == BOTO_WIIU_TV ? "Wii U TV picture" :
                                                           "Wii U GamePad picture"),
          nullptr);
    }
    s_device->Copy(*picture, shown.picture->texture.get());
    shown.is_new = true;
    any = true;
  }
  if (!any)
    return;
  s_device->Submit();

  const std::lock_guard lock(s_mutex);
  for (Screen& screen : s_screens)
    screen.copying.reset();
  s_changed.notify_all();
}

#ifdef ENABLE_VR
// What Gaze-Dim Secondary Screen, Secondary Screen Opacity and Gamma do to a picture. No runtime is
// sure to do them to a layer (SteamVR has no colour scale).
class Shade
{
public:
  struct Look
  {
    float brightness = 1.0f;
    float alpha = 1.0f;
    float power = 1.0f;
    bool operator==(const Look&) const = default;
  };

  // Null: it cannot.
  AbstractTexture* Draw(const AbstractTexture* picture, const Look& look)
  {
    const TextureConfig config(picture->GetWidth(), picture->GetHeight(), 1, 1, 1,
                               AbstractTextureFormat::RGBA8, AbstractTextureFlag_RenderTarget,
                               AbstractTextureType::Texture_2DArray);
    if (!m_pipeline && !CreatePipeline())
      return nullptr;
    if (!m_texture || m_texture->GetConfig() != config)
    {
      m_framebuffer.reset();
      m_texture = g_gfx->CreateTexture(config, "Wii U shaded picture");
      if (m_texture)
        m_framebuffer = g_gfx->CreateFramebuffer(m_texture.get(), nullptr);
    }
    if (!m_framebuffer)
      return nullptr;

    g_gfx->BeginUtilityDrawing();
    const std::array<float, 8> uniforms{0.0f,           0.0f,       1.0f,      1.0f,
                                        look.brightness, look.alpha, look.power};
    g_vertex_manager->UploadUtilityUniforms(&uniforms, sizeof(uniforms));
    g_gfx->SetAndDiscardFramebuffer(m_framebuffer.get());
    g_gfx->SetViewportAndScissor(m_framebuffer->GetRect());
    g_gfx->SetPipeline(m_pipeline.get());
    g_gfx->SetTexture(0, picture);
    g_gfx->SetSamplerState(0, RenderState::GetPointSamplerState());
    g_gfx->Draw(0, 3);
    g_gfx->EndUtilityDrawing();
    m_texture->FinishedRendering();
    return m_texture.get();
  }

private:
  bool CreatePipeline()
  {
    if (std::exchange(m_tried, true))
      return false;
    m_shader = g_gfx->CreateShaderFromSource(
        ShaderStage::Pixel, FramebufferShaderGen::GenerateShadedCopyPixelShader(), nullptr,
        "Shaded copy pixel shader");
    if (!m_shader)
      return false;
    AbstractPipelineConfig config;
    config.vertex_shader = g_shader_cache->GetTextureCopyVertexShader();
    config.pixel_shader = m_shader.get();
    config.rasterization_state = RenderState::GetNoCullRasterizationState(PrimitiveType::Triangles);
    config.depth_state = RenderState::GetNoDepthTestingDepthState();
    config.blending_state = RenderState::GetNoBlendingBlendState();
    config.framebuffer_state = RenderState::GetRGBA8FramebufferState();
    config.usage = AbstractPipelineUsage::Utility;
    m_pipeline = g_gfx->CreatePipeline(config);
    return m_pipeline != nullptr;
  }

  bool m_tried = false;
  std::unique_ptr<AbstractShader> m_shader;
  std::unique_ptr<AbstractPipeline> m_pipeline;
  std::unique_ptr<AbstractTexture> m_texture;
  std::unique_ptr<AbstractFramebuffer> m_framebuffer;
};
std::unique_ptr<Shade> s_shade;
Shade::Look s_shown_look;  // as it was asked for
bool s_see_through = false;

Shade::Look GetLook()
{
  // In steps, so that a fade ends.
  Shade::Look look{.brightness = std::round(VR::g_openxr->GetSecondBrightness() * 100.0f) / 100.0f};
  // As the main one (Presenter::RenderXFBToOpenXR).
  if (g_ActiveConfig.vr_gamma > 1.01f)
    look.power = g_ActiveConfig.color_correction.fGameGamma / g_ActiveConfig.vr_gamma;
  if (VR::g_openxr->IsSecondScreenOnWrist())
    look.alpha = static_cast<float>(g_ActiveConfig.vr_wrist_screen_opacity) / 100.0f;
  return look;
}

// The second screen's picture to its panel in the headset.
void ShowOnPanel(int index, bool is_new)
{
  if (!VR::g_openxr || !VR::g_openxr->GetSwapchain())
    return;
  AbstractTexture* const texture =
      s_shown[index].picture ? s_shown[index].picture->texture.get() : nullptr;
  if (!texture || g_ActiveConfig.vr_hide_secondary_screen)
  {
    VR::g_openxr->SetSecondScreen(XR_NULL_HANDLE);
    s_panel_waits = true;
    return;
  }
  const Shade::Look look = GetLook();
  if (!is_new && !s_panel_waits && look == s_shown_look)
    return;
  // Nobody sees it while the headset is off.
  if (!VR::g_openxr->IsSessionRunning() || !VR::g_openxr->ShouldRender())
  {
    s_panel_waits = true;
    return;
  }
  const auto panel = index == BOTO_WIIU_TV ? VR::IOpenXRSwapchain::Panel::Tv :
                                             VR::IOpenXRSwapchain::Panel::GamePad;
  VR::IOpenXRSwapchain* const swapchain = VR::g_openxr->GetSwapchain();
  AbstractTexture* picture = texture;
  bool see_through = false;
  if (look != Shade::Look{})
  {
    if (!s_shade)
      s_shade = std::make_unique<Shade>();
    if (AbstractTexture* const shaded = s_shade->Draw(texture, look))
    {
      picture = shaded;
      see_through = look.alpha < 1.0f;
    }
  }
  s_panel_waits = !swapchain->CopyToPanel(panel, picture);
  if (!s_panel_waits)
  {
    s_shown_look = look;
    s_see_through = see_through;
  }
  VR::g_openxr->SetSecondScreen(
      swapchain->GetPanelSwapchain(panel),
      {static_cast<int32_t>(texture->GetWidth()), static_cast<int32_t>(texture->GetHeight())},
      s_see_through);
}
#endif
}  // namespace

bool IsRunning()
{
  return s_running.load(std::memory_order_acquire);
}

void OnTick()
{
  if (IsRunning() && IsPresentDue())
    WakeVideoThread();
}

void RunOnVideoThread()
{
  if (!IsRunning())
    return;

  UpdateStereo();
  TakePictures();
  // Not before there are two.
  const bool swap = g_ActiveConfig.vr_swap_screens && s_shown[BOTO_WIIU_TV].picture &&
                    s_shown[BOTO_WIIU_GAMEPAD].picture;
  const bool swapped_now = std::exchange(s_swapped, swap) != swap;
  Shown& main = s_shown[swap ? BOTO_WIIU_GAMEPAD : BOTO_WIIU_TV];
  const int second_index = swap ? BOTO_WIIU_TV : BOTO_WIIU_GAMEPAD;
  Shown& second = s_shown[second_index];
  const bool main_is_new = std::exchange(main.is_new, false) || (swapped_now && main.picture);
  const bool second_is_new = std::exchange(second.is_new, false) || swapped_now;
#ifdef ENABLE_VR
  ShowOnPanel(second_index, second_is_new);
#endif
  const bool show_second = second.picture && !g_ActiveConfig.vr_hide_secondary_screen;
  g_presenter->SetSecondPicture(
      show_second ? std::shared_ptr<AbstractTexture>(second.picture, second.picture->texture.get()) :
                    nullptr);
  // In the headset it has a swapchain of its own, and the window shows the main one.
  if (second_is_new && show_second && !g_ActiveConfig.VRSessionActive())
    s_second_waits.store(true, std::memory_order_relaxed);

  if (main_is_new)
    g_presenter->ShowLibraryPicture(main.picture, nullptr, NATIVE_WIDTH, NATIVE_HEIGHT);
  else if (IsPresentDue())
    g_presenter->ShowLibraryPicture(nullptr, nullptr, NATIVE_WIDTH, NATIVE_HEIGHT);
  else
    return;
  s_second_waits.store(false, std::memory_order_relaxed);
  s_last_present_us.store(Common::Timer::NowUs(), std::memory_order_relaxed);

  // The end of a frame, which a GameCube game's command stream says.
  CheckForConfigChanges();
}

WindowPlaces PlaceInWindow(int width, int height, float main_aspect, float second_aspect, int layout,
                           int gap, float scale)
{
  const float window_width = static_cast<float>(std::max(width, 1));
  const float window_height = static_cast<float>(std::max(height, 1));
  const float ratio = std::clamp(scale * 0.5f, 0.125f, 4.0f);
  const float space = static_cast<float>(gap) * WINDOW_GAP * window_height;
  const bool side_by_side = layout == 1;
  // Of the main one: the rest follows.
  float h;
  if (side_by_side)
  {
    h = std::min((window_width - space) / (main_aspect + ratio * second_aspect),
                 window_height / std::max(1.0f, ratio));
  }
  else
  {
    h = std::min((window_height - space) / (1.0f + ratio),
                 window_width / std::max(main_aspect, ratio * second_aspect));
  }
  const float w = h * main_aspect;
  const float second_h = h * ratio;
  const float second_w = second_h * second_aspect;
  const auto place = [](float x, float y, float rect_width, float rect_height) {
    const int left = static_cast<int>(std::lround(x)), top = static_cast<int>(std::lround(y));
    return MathUtil::Rectangle<int>(left, top, left + static_cast<int>(std::lround(rect_width)),
                                    top + static_cast<int>(std::lround(rect_height)));
  };
  if (side_by_side)
  {
    const float left = (window_width - (w + space + second_w)) * 0.5f;
    return {place(left, (window_height - h) * 0.5f, w, h),
            place(left + w + space, (window_height - second_h) * 0.5f, second_w, second_h)};
  }
  const float top = (window_height - (h + space + second_h)) * 0.5f;
  return {place((window_width - w) * 0.5f, top, w, h),
          place((window_width - second_w) * 0.5f, top + h + space, second_w, second_h)};
}

PicturePlaces PlaceInPicture(int main_width, int main_height, float second_aspect, int layout,
                             int gap, float scale)
{
  // Large, as the places are whole pixels.
  constexpr int HEIGHT = 9000, WIDTH = 16000;
  const WindowPlaces window =
      PlaceInWindow(WIDTH, HEIGHT, static_cast<float>(main_width) / main_height, second_aspect,
                    layout, gap, scale);
  const int left = std::min(window.main.left, window.second.left);
  const int top = std::min(window.main.top, window.second.top);
  const double size = static_cast<double>(main_height) / window.main.GetHeight();
  const auto place = [&](const MathUtil::Rectangle<int>& from, int width, int height) {
    const int x = static_cast<int>(std::lround((from.left - left) * size));
    const int y = static_cast<int>(std::lround((from.top - top) * size));
    return MathUtil::Rectangle<int>(x, y, x + width, y + height);
  };
  PicturePlaces places;
  places.main = place(window.main, main_width, main_height);
  places.second = place(window.second, static_cast<int>(std::lround(window.second.GetWidth() * size)),
                        static_cast<int>(std::lround(window.second.GetHeight() * size)));
  places.width = std::max(places.main.right, places.second.right);
  places.height = std::max(places.main.bottom, places.second.bottom);
  return places;
}

void SetWindowPlaces(const MathUtil::Rectangle<int>& main, const MathUtil::Rectangle<int>& second)
{
  const std::lock_guard lock(s_mouse_mutex);
  s_mouse.gamepad = !IsRunning() ? MathUtil::Rectangle<int>{} : s_swapped ? main : second;
  if (s_mouse.touching && s_mouse.gamepad.GetWidth() <= 0)
  {
    s_mouse.touching = false;
    UpdateTouch();
  }
}

std::optional<TouchpadDot> GetTouchpadDot()
{
  const auto point = WiiUPads::GetTouchpadDot();
  if (!point || !IsRunning())
    return std::nullopt;
  const std::lock_guard lock(s_mouse_mutex);
  const MathUtil::Rectangle<int>& area = s_mouse.gamepad;
  if (area.GetWidth() <= 0)
    return std::nullopt;
  return TouchpadDot{area.left + (*point)[0] * area.GetWidth(),
                     area.top + (*point)[1] * area.GetHeight(),
                     std::max(3.0f, area.GetHeight() * 0.015f)};
}

void OnMouseMove(float x, float y, int width, int height)
{
  const std::lock_guard lock(s_mouse_mutex);
  s_mouse.x = x;
  s_mouse.y = y;
  if (g_ActiveConfig.VRSessionActive())
  {
    if (WiiUPads::IsMouseOwned())
    {
      s_mouse.touching = false;
      return;
    }
    const bool shown = IsRunning() && (Config::Get(Config::GFX_VR_SWAP_SCREENS) ||
                                       !Config::Get(Config::GFX_VR_HIDE_SECONDARY_SCREEN));
    s_mouse.gamepad = shown ? MathUtil::Rectangle<int>(0, 0, width, height) :
                              MathUtil::Rectangle<int>{};
    const bool inside = shown && x >= 0 && x < width && y >= 0 && y < height;
    WiiUPads::SetMousePoint(inside ? std::optional(std::array{x / width, y / height}) :
                                     std::nullopt);
    if (!shown && std::exchange(s_mouse.touching, false))
      UpdateTouch();
  }
  if (s_mouse.touching)
    UpdateTouch();
}

void OnMouseButtons(u32 buttons)
{
  const std::lock_guard lock(s_mouse_mutex);
  const bool down = (buttons & 1) != 0;
  if (std::exchange(s_mouse.down, down) == down)
    return;
  if (g_ActiveConfig.VRSessionActive() && WiiUPads::IsMouseOwned())
  {
    s_mouse.touching = false;
    return;
  }
  const MathUtil::Rectangle<int>& area = s_mouse.gamepad;
  // It goes on past the edge, held there.
  const bool touching = down && s_mouse.x >= area.left && s_mouse.x < area.right &&
                        s_mouse.y >= area.top && s_mouse.y < area.bottom;
  if (std::exchange(s_mouse.touching, touching) != touching)
    UpdateTouch();
}

Stereo GetStereo()
{
  const std::lock_guard lock(s_mutex);
  return s_stereo;
}

BotoWiiUFoveation GetFoveation()
{
  const std::lock_guard lock(s_mutex);
  return s_foveation;
}

void SetGaze([[maybe_unused]] const std::optional<std::array<float, 2>>& point,
             [[maybe_unused]] float view_size)
{
#ifdef ENABLE_VR
  BotoWiiUFoveation foveation{};
  if (point && g_ActiveConfig.vr_foveation_level > Config::GFX_VR_FOVEATION_LEVEL_OFF)
  {
    const VR::Foveation::Rings rings = VR::Foveation::ClampRings(
        g_ActiveConfig.vr_foveation_inner_ring, g_ActiveConfig.vr_foveation_middle_ring,
        g_ActiveConfig.vr_foveation_middle_rate, g_ActiveConfig.vr_foveation_outer_rate);
    foveation = {.on = 1,
                 .centre = {(*point)[0], (*point)[1]},
                 .inner = static_cast<float>(rings.inner_pct) * 0.01f * view_size,
                 .middle = static_cast<float>(std::max(rings.inner_pct, rings.middle_pct)) * 0.01f *
                           view_size,
                 .middle_rate = VR::Foveation::RateByte(rings.middle_rate),
                 .outer_rate = VR::Foveation::RateByte(rings.outer_rate)};
  }
  const std::lock_guard lock(s_mutex);
  s_foveation = foveation;
#endif
}

Connection Connect()
{
  s_device = g_gfx->CreateWiiUDevice();
  if (!s_device || !s_device->GetVulkan())
  {
    Connection connection;
    connection.error = Common::GetStringT("This graphics card or its driver can't run Wii U games.");
    return connection;
  }

  s_screens = {};
  s_stereo = {};
  s_foveation = {};
  const u32 texel = s_device->GetShadingRateTexelSize();
  s_callbacks = {.user = nullptr,
                 .width = {TV_WIDTH, GAMEPAD_WIDTH},
                 .height = {TV_HEIGHT, GAMEPAD_HEIGHT},
                 .picture = OnPicture,
                 // Its shaders are always made for it, so that 3D goes on and off in the game.
                 .stereo = {.mode = BOTO_WIIU_3D_GEOMETRY},
                 .shading_rate_texel = {texel, texel}};
  INFO_LOG_FMT(VIDEO, "Wii U: shading rate texel {}", texel);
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
      s_shown = {};
      s_swapped = s_second_waits = s_panel_waits = false;
      g_presenter->SetSecondPicture(nullptr);
#ifdef ENABLE_VR
      s_shade.reset();
      s_shown_look = {};
      s_see_through = false;
      if (VR::g_openxr)
        VR::g_openxr->SetSecondScreen(XR_NULL_HANDLE);
#endif
    });
    const std::lock_guard lock(s_mouse_mutex);
    s_mouse = {};
    UpdateTouch();
  }
  s_device.reset();
}
}  // namespace WiiUVideo
