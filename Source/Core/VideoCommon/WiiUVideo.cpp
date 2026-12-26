// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "VideoCommon/WiiUVideo.h"

#include <array>
#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>

#include "Common/CommonTypes.h"
#include "Common/MsgHandler.h"
#include "Common/Timer.h"
#include "Core/System.h"
#include "VideoCommon/AbstractFramebuffer.h"
#include "VideoCommon/AbstractGfx.h"
#include "VideoCommon/AbstractTexture.h"
#include "VideoCommon/AsyncRequests.h"
#include "VideoCommon/Fifo.h"
#include "VideoCommon/Present.h"
#include "VideoCommon/TextureCacheBase.h"
#include "VideoCommon/VideoConfig.h"
#include "VideoCommon/WiiUPicture.h"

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

// The CPU thread's: made by Connect(), used by the video thread until Disconnect().
std::unique_ptr<Device> s_device;
BotoWiiUVideo s_callbacks{};

// The video thread's.
std::shared_ptr<TCacheEntry> s_tv;
std::shared_ptr<AbstractTexture> s_gamepad;
u64 s_last_present_us = 0;

void WakeVideoThread()
{
  Core::System::GetInstance().GetFifo().WakeGpuLoop();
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

TextureConfig GetConfig(const BotoWiiUPicture& picture, u32 layers)
{
  return TextureConfig(picture.width, picture.height, 1, layers, 1, AbstractTextureFormat::RGBA8, 0,
                       AbstractTextureType::Texture_2DArray);
}

// The library's images into Boto's own textures. False: the TV has nothing new.
bool TakePictures()
{
  const std::optional<BotoWiiUPicture> tv = Take(BOTO_WIIU_TV);
  const std::optional<BotoWiiUPicture> gamepad = Take(BOTO_WIIU_GAMEPAD);
  if (!tv && !gamepad)
    return false;

  if (tv)
  {
    // Side by Side and the headset's 3D screen show a layer to each eye, whatever is in it.
    const bool both_eyes = g_ActiveConfig.stereo_mode != StereoMode::Off &&
                           g_ActiveConfig.stereo_mode != StereoMode::OpenXR;
    const TextureConfig config = GetConfig(*tv, both_eyes ? 2 : 1);
    if (!s_tv || s_tv->texture->GetConfig() != config)
    {
      s_tv = std::make_shared<TCacheEntry>(g_gfx->CreateTexture(config, "Wii U TV picture"),
                                           nullptr);
    }
    s_device->Copy(*tv, s_tv->texture.get());
  }
  if (gamepad)
  {
    const TextureConfig config = GetConfig(*gamepad, 1);
    if (!s_gamepad || s_gamepad->GetConfig() != config)
      s_gamepad = g_gfx->CreateTexture(config, "Wii U GamePad picture");
    s_device->Copy(*gamepad, s_gamepad.get());
  }
  s_device->Submit();

  const std::lock_guard lock(s_mutex);
  for (Screen& screen : s_screens)
    screen.copying.reset();
  s_changed.notify_all();
  return tv.has_value();
}
}  // namespace

bool IsRunning()
{
  return s_running.load(std::memory_order_acquire);
}

std::shared_ptr<AbstractTexture> GetGamePadPicture()
{
  return s_gamepad;
}

void RunOnVideoThread()
{
  if (!IsRunning())
    return;

  if (TakePictures())
    g_presenter->ShowLibraryPicture(s_tv, nullptr, NATIVE_WIDTH, NATIVE_HEIGHT);
  else if (Common::Timer::NowUs() - s_last_present_us >= IDLE_PRESENT_US)
    g_presenter->ShowLibraryPicture(nullptr, nullptr, NATIVE_WIDTH, NATIVE_HEIGHT);
  else
    return;
  s_last_present_us = Common::Timer::NowUs();

  // The end of a frame, which a GameCube game's command stream says.
  CheckForConfigChanges();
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
  s_callbacks = {.user = nullptr,
                 .width = {TV_WIDTH, GAMEPAD_WIDTH},
                 .height = {TV_HEIGHT, GAMEPAD_HEIGHT},
                 .picture = OnPicture};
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
      s_tv.reset();
      s_gamepad.reset();
    });
  }
  s_device.reset();
}
}  // namespace WiiUVideo
