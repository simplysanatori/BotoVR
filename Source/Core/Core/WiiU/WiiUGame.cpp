// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/WiiU/WiiUGame.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <memory>
#include <thread>
#include <utility>

#include "AudioCommon/Mixer.h"
#include "AudioCommon/SoundStream.h"

#include "Common/CommonPaths.h"
#include "Common/FileUtil.h"
#include "Common/Logging/Log.h"
#include "Common/MsgHandler.h"

#include "Core/CPUThreadConfigCallback.h"
#include "Core/Config/MainSettings.h"
#include "Core/Core.h"
#include "Core/CoreTiming.h"
#include "Core/HW/CPU.h"
#include "Core/HW/SystemTimers.h"
#include "Core/System.h"
#include "Core/WiiU/WiiUSound.h"

#include "InputCommon/ControllerInterface/ControllerInterface.h"

#include "VideoCommon/PerformanceMetrics.h"
#include "VideoCommon/WiiUPicture.h"
#include "VideoCommon/WiiUVideo.h"

namespace WiiU
{
namespace
{
using Clock = std::chrono::steady_clock;

// How often the controllers are read: a game asks once a frame, and gets what is no older than this.
constexpr auto INPUT_INTERVAL = std::chrono::milliseconds(2);
constexpr u32 SOUND_RATE = 48000;
// The clock doesn't jump when the computer slept.
constexpr double LONGEST_STEP = 0.1;

BotoWiiUPad ConvertPad(const WiiUPadStatus& status)
{
  BotoWiiUPad pad{};
  pad.buttons = status.buttons;
  pad.left_x = status.left_x;
  pad.left_y = status.left_y;
  pad.right_x = status.right_x;
  pad.right_y = status.right_y;
  if (status.touch)
  {
    pad.touching = 1;
    pad.touch_x = (*status.touch)[0];
    pad.touch_y = (*status.touch)[1];
  }
  pad.has_motion = status.has_motion;
  std::ranges::copy(status.gyro, pad.gyro);
  std::ranges::copy(status.accel, pad.accel);
  return pad;
}
}  // namespace

Devices GetDevices(Core::System& system)
{
  WiiUPads::ResetTouchpads();
  Devices devices;
  devices.update_input = [] {
    // As the video and serial interfaces do for a GameCube game.
    Core::UpdateInputGate(!Config::Get(Config::MAIN_INPUT_BACKGROUND_INPUT),
                          Config::Get(Config::MAIN_LOCK_CURSOR));
    g_controller_interface.SetCurrentInputChannel(ciface::InputChannel::SerialInterface);
    g_controller_interface.UpdateInput();
    WiiUPads::UpdateTouchpads();
  };
  devices.read_pad = WiiUPads::GetStatus;
  devices.rumble = WiiUPads::SetRumble;
  const auto mix = std::make_shared<SoundMix>([&system](const s16* samples, size_t count) {
    if (SoundStream* const stream = system.GetSoundStream())
      stream->GetMixer()->PushWiiUSamples(samples, count);
  });
  devices.audio = [mix](int screen, const s16* samples, size_t count) {
    if (screen == BOTO_WIIU_TV)
      mix->PushTV(samples, count);
    else
      mix->PushGamePad(samples, count);
  };
  return devices;
}

Folders GetFolders()
{
  return {.data = File::GetSysDirectory() + "WiiU",
          .user = File::GetUserPath(D_USER_IDX) + "WiiU",
          .cache = File::GetUserPath(D_CACHE_IDX) + "WiiU"};
}

Game::Game(Core::System& system, const Library& library, Devices devices)
    : m_system(system), m_library(library), m_devices(std::move(devices))
{
}

std::unique_ptr<Game> Game::Open(Core::System& system, const Library& library, Devices devices,
                                 const BotoWiiUVulkan* vulkan, const BotoWiiUVideo* video,
                                 const Folders& folders, const std::string& path,
                                 std::string* error)
{
  for (const std::string& folder : {folders.user, folders.cache})
  {
    if (!File::CreateFullPath(folder + DIR_SEP))
    {
      *error = Common::FmtFormatT("The folder {0} could not be made.", folder);
      return nullptr;
    }
  }

  std::unique_ptr<Game> game(new Game(system, library, std::move(devices)));
  const BotoWiiUHost host{.user = game.get(),
                          .log = OnLog,
                          .audio = OnAudio,
                          .read_pad = OnReadPad,
                          .rumble = OnRumble};
  const BotoWiiUFolders named{folders.data.c_str(), folders.user.c_str(), folders.cache.c_str()};
  // The library asks who is there as it opens the game.
  game->ReadPads();
  std::array<char, 512> reason{};
  game->m_game = library.open(&host, vulkan, video, &named, path.c_str(), reason.data(),
                              reason.size());
  if (!game->m_game)
  {
    reason.back() = '\0';
    ERROR_LOG_FMT(BOOT, "Wii U: the game did not open: {}", reason.data());
    // The library's texts are whole sentences.
    *error = reason[0] ? std::string(reason.data()) :
                         Common::GetStringT("The Wii U game could not start.");
    return nullptr;
  }
  // Until Run().
  library.pause(game->m_game, 1);
  return game;
}

Game::~Game()
{
  if (m_game)
    m_library.close(m_game);
  for (size_t i = 0; i < m_rumbles.size(); ++i)
  {
    if (m_rumbles[i])
      m_devices.rumble(static_cast<int>(i), false);
  }
}

void Game::Run()
{
  // A pause stopped the motors.
  m_rumbles = {};
  auto& core_timing = m_system.GetCoreTiming();
  const double ticks_per_second = m_system.GetSystemTimers().GetTicksPerSecond();

  m_library.pause(m_game, 0);
  Clock::time_point last = Clock::now();
  const auto& cpu = m_system.GetCPU();
  while (cpu.GetState() == CPU::State::Running)
  {
    CPUThreadConfigCallback::CheckForConfigChanges();
    ReadPads();
    ApplyRumble();
    ApplySpeed();
    ApplyView();
    if (!m_library.running(m_game))
    {
      OnStopped();
      break;
    }

    WiiUVideo::OnTick();
    std::this_thread::sleep_for(INPUT_INTERVAL);
    // Boto counts time in the GameCube's cycles.
    const Clock::time_point now = Clock::now();
    const double seconds =
        std::min(std::chrono::duration<double>(now - last).count(), LONGEST_STEP);
    last = now;
    core_timing.AdvanceWithoutEvents(static_cast<s64>(seconds * ticks_per_second));
    m_system.GetPerfMetrics().CountPerformanceMarker(
        m_sound_frames.load(std::memory_order_relaxed), SOUND_RATE);
  }
  m_library.pause(m_game, 1);
}

void Game::OnStopped()
{
  if (!std::exchange(m_stopped, true))
  {
    if (const char* const error = m_library.error(m_game))
      m_error = error;
    NOTICE_LOG_FMT(CORE, "Wii U: the game stopped: {}", m_error);
  }
  m_system.GetCPU().Break();
  // No question about it: the game is over.
  Core::QueueHostJob(&Core::Stop, false);
}

void Game::ReadPads()
{
  m_devices.update_input();
  std::array<Pad, WiiUPads::COUNT> pads;
  for (size_t i = 0; i < pads.size(); ++i)
  {
    const WiiUPadStatus status = m_devices.read_pad(static_cast<int>(i));
    pads[i].connected = status.connected;
    pads[i].state = ConvertPad(status);
  }
  const std::lock_guard lock(m_pads_lock);
  for (size_t i = 0; i < pads.size(); ++i)
  {
    m_pads[i].connected = pads[i].connected;
    m_pads[i].state = pads[i].state;
  }
}

void Game::ApplyRumble()
{
  for (size_t i = 0; i < m_rumbles.size(); ++i)
  {
    bool on;
    {
      const std::lock_guard lock(m_pads_lock);
      on = m_pads[i].rumble;
    }
    if (std::exchange(m_rumbles[i], on) != on)
      m_devices.rumble(static_cast<int>(i), on);
  }
}

void Game::ApplySpeed()
{
  // Dolphin's 0 is as fast as it goes.
  constexpr int FASTEST = 1000;
  const float speed = Config::Get(Config::MAIN_EMULATION_SPEED);
  const bool unlimited = speed <= 0.0f || Core::GetIsThrottlerTempDisabled();
  const int percent = unlimited ? FASTEST : static_cast<int>(std::lround(speed * 100.0f));
  if (std::exchange(m_speed, percent) != percent)
    m_library.speed(m_game, percent);
}

void Game::ApplyView()
{
  const WiiUVideo::Stereo stereo = WiiUVideo::GetStereo();
  if (std::exchange(m_stereo, stereo.serial) != stereo.serial)
    m_library.set_3d(m_game, &stereo.view);
  const BotoWiiUFoveation foveation = WiiUVideo::GetFoveation();
  m_library.set_foveation(m_game, &foveation);
}

void Game::OnLog(void*, int level, const char* text)
{
  if (level <= 1)
    ERROR_LOG_FMT(CORE, "Wii U: {}", text);
  else
    INFO_LOG_FMT(CORE, "Wii U: {}", text);
}

void Game::OnAudio(void* user, int screen, const int16_t* stereo, size_t frames)
{
  Game* const game = static_cast<Game*>(user);
  if (screen == BOTO_WIIU_TV)
    game->m_sound_frames.fetch_add(static_cast<s64>(frames), std::memory_order_relaxed);
  game->m_devices.audio(screen, stereo, frames);
}

int Game::OnReadPad(void* user, int player, BotoWiiUPad* pad)
{
  if (player < 0 || player >= WiiUPads::COUNT)
    return 0;
  Game* const game = static_cast<Game*>(user);
  const std::lock_guard lock(game->m_pads_lock);
  *pad = game->m_pads[player].state;
  return game->m_pads[player].connected ? 1 : 0;
}

void Game::OnRumble(void* user, int player, int on)
{
  if (player < 0 || player >= WiiUPads::COUNT)
    return;
  Game* const game = static_cast<Game*>(user);
  const std::lock_guard lock(game->m_pads_lock);
  game->m_pads[player].rumble = on != 0;
}
}  // namespace WiiU
