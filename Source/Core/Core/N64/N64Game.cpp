// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/N64/N64Game.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include <fmt/format.h>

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
#include "Core/HW/GCPad.h"
#include "Core/HW/GCPadEmu.h"
#include "Core/HW/SI/SI_Device.h"
#include "Core/HW/SI/SI_DeviceGCController.h"
#include "Core/HW/SystemTimers.h"
#include "Core/System.h"

#include "DiscIO/N64Rom.h"

#include "InputCommon/ControllerInterface/ControllerInterface.h"
#include "InputCommon/GCAdapter.h"
#include "InputCommon/GCPadStatus.h"

#include "VideoCommon/PerformanceMetrics.h"

namespace N64
{
namespace
{
// How far an N64 stick goes, and how far a GameCube stick does: its gate is in the pad's range.
constexpr double STICK_RANGE = 80;
constexpr double GC_STICK_RANGE = GCPad::MAIN_STICK_GATE_RADIUS * GCPadStatus::MAIN_STICK_RADIUS;
// Half way: the C stick held at an angle is two C buttons.
constexpr int C_THRESHOLD =
    static_cast<int>(GCPad::C_STICK_GATE_RADIUS * GCPadStatus::C_STICK_RADIUS / 2);
// For a mapping that has no full press of a trigger.
constexpr u8 TRIGGER_THRESHOLD = 0x80;

s8 ConvertAxis(u8 value, u8 centre)
{
  const double position = (int(value) - int(centre)) * STICK_RANGE / GC_STICK_RANGE;
  return static_cast<s8>(std::lround(std::clamp(position, -STICK_RANGE, STICK_RANGE)));
}

SerialInterface::SIDevices GetPort(int port)
{
  return Config::Get(Config::GetInfoForSIDevice(port));
}
}  // namespace

BotoN64Pad ConvertPad(const GCPadStatus& status)
{
  static constexpr std::array<std::pair<u16, u16>, 10> BUTTONS{{
      {PAD_BUTTON_A, BOTO_N64_A},
      {PAD_BUTTON_B, BOTO_N64_B},
      {PAD_BUTTON_START, BOTO_N64_START},
      {PAD_TRIGGER_Z, BOTO_N64_Z},
      {PAD_TRIGGER_L, BOTO_N64_L},
      {PAD_TRIGGER_R, BOTO_N64_R},
      {PAD_BUTTON_LEFT, BOTO_N64_DPAD_L},
      {PAD_BUTTON_RIGHT, BOTO_N64_DPAD_R},
      {PAD_BUTTON_DOWN, BOTO_N64_DPAD_D},
      {PAD_BUTTON_UP, BOTO_N64_DPAD_U},
  }};

  BotoN64Pad pad{};
  for (const auto& [from, to] : BUTTONS)
  {
    if (status.button & from)
      pad.buttons |= to;
  }
  if (status.triggerLeft >= TRIGGER_THRESHOLD)
    pad.buttons |= BOTO_N64_L;
  if (status.triggerRight >= TRIGGER_THRESHOLD)
    pad.buttons |= BOTO_N64_R;

  const int c_x = int(status.substickX) - GCPadStatus::C_STICK_CENTER_X;
  const int c_y = int(status.substickY) - GCPadStatus::C_STICK_CENTER_Y;
  if (c_x <= -C_THRESHOLD)
    pad.buttons |= BOTO_N64_C_L;
  if (c_x >= C_THRESHOLD)
    pad.buttons |= BOTO_N64_C_R;
  if (c_y <= -C_THRESHOLD)
    pad.buttons |= BOTO_N64_C_D;
  if (c_y >= C_THRESHOLD)
    pad.buttons |= BOTO_N64_C_U;

  pad.stick_x = ConvertAxis(status.stickX, GCPadStatus::MAIN_STICK_CENTER_X);
  pad.stick_y = ConvertAxis(status.stickY, GCPadStatus::MAIN_STICK_CENTER_Y);
  return pad;
}

Devices GetDevices(Core::System& system)
{
  Devices devices;
  devices.update_input = [] {
    // As the video and serial interfaces do for a GameCube game.
    Core::UpdateInputGate(!Config::Get(Config::MAIN_INPUT_BACKGROUND_INPUT),
                          Config::Get(Config::MAIN_LOCK_CURSOR));
    g_controller_interface.SetCurrentInputChannel(ciface::InputChannel::SerialInterface);
    g_controller_interface.UpdateInput();
  };
  devices.read_pad = [](int port, GCPadStatus* status) {
    const SerialInterface::SIDevices device = GetPort(port);
    if (device == SerialInterface::SIDEVICE_WIIU_ADAPTER)
    {
      *status = GCAdapter::Input(port);
      return GCAdapter::DeviceConnected(port);
    }
    if (!SerialInterface::SIDevice_IsGCController(device) ||
        device == SerialInterface::SIDEVICE_AM_BASEBOARD)
    {
      return false;
    }
    *status = Pad::GetStatus(port);
    // A controller that is off is a pad nobody touches: many games look for pads only once, when
    // they start.
    if (!status->isConnected)
      *status = {};
    return true;
  };
  devices.rumble = [](int port, bool on) {
    SerialInterface::CSIDevice_GCController::Rumble(port, on ? 1.0 : 0.0, GetPort(port));
  };
  devices.audio = [&system](const s16* samples, size_t count, u32 rate) {
    if (SoundStream* const stream = system.GetSoundStream())
      stream->GetMixer()->PushN64Samples(samples, count, rate);
  };
  return devices;
}

std::string GetSaveDirectory(const DiscIO::N64Rom& rom)
{
  return fmt::format("{}N64" DIR_SEP "Saves" DIR_SEP "{}-{:08X}{:08X}" DIR_SEP,
                     File::GetUserPath(D_USER_IDX), rom.game_code.empty() ? "NONE" : rom.game_code,
                     rom.crc1, rom.crc2);
}

Game::Game(Core::System& system, const Library& library, Devices devices)
    : m_system(system), m_library(library), m_devices(std::move(devices))
{
}

std::unique_ptr<Game> Game::Open(Core::System& system, const Library& library, Devices devices,
                                 const BotoN64Vulkan* vulkan, const BotoN64Video* video,
                                 std::span<const u8> rom, const std::string& save_directory,
                                 std::string* error)
{
  if (!File::CreateFullPath(save_directory))
  {
    *error = Common::FmtFormatT("The folder for this game's saves could not be made: {0}",
                                save_directory);
    return nullptr;
  }

  std::unique_ptr<Game> game(new Game(system, library, std::move(devices)));
  const BotoN64Host host{.user = game.get(),
                         .log = OnLog,
                         .audio = OnAudio,
                         .read_pad = OnReadPad,
                         .rumble = OnRumble};
  // The library may ask for them as it opens the game.
  game->ReadPads();
  std::array<char, 512> reason{};
  game->m_game = library.open(&host, vulkan, video, rom.data(), rom.size(), save_directory.c_str(),
                              reason.data(), reason.size());
  if (!game->m_game)
  {
    reason.back() = '\0';
    ERROR_LOG_FMT(BOOT, "N64: the game did not open: {}", reason.data());
    // The library's texts are whole sentences.
    *error = reason[0] ? std::string(reason.data()) :
                         Common::GetStringT("The N64 game could not start.");
    return nullptr;
  }
  return game;
}

Game::~Game()
{
  if (m_game)
    m_library.close(m_game);
}

void Game::Run()
{
  // A pause stopped the motors, and the game says only when that changes.
  for (int port = 0; port < PADS; ++port)
  {
    if (m_pads[port].rumble)
      m_devices.rumble(port, true);
  }

  const auto& cpu = m_system.GetCPU();
  while (cpu.GetState() == CPU::State::Running)
    RunFrame();
}

void Game::SingleStep()
{
  // The debugger's step. There is no smaller one than a frame.
  if (!m_stopped)
    RunFrame();
}

void Game::ReadPads()
{
  m_devices.update_input();
  for (int port = 0; port < PADS; ++port)
  {
    GCPadStatus status;
    Pad& pad = m_pads[port];
    pad.connected = m_devices.read_pad(port, &status);
    pad.state = pad.connected ? ConvertPad(status) : BotoN64Pad{};
  }
}

void Game::RunFrame()
{
  CPUThreadConfigCallback::CheckForConfigChanges();

  ReadPads();
  if (m_stopped || !m_library.run_frame(m_game))
  {
    if (!std::exchange(m_stopped, true))
    {
      if (const char* const error = m_library.error(m_game))
        m_error = error;
      NOTICE_LOG_FMT(CORE, "N64: the game stopped: {}", m_error);
    }
    m_system.GetCPU().Break();
    // No question about it: the game is over.
    Core::QueueHostJob(&Core::Stop, false);
    return;
  }

  // The library runs as fast as it can. Boto's own clock and throttle keep the time, so that
  // Emulation Speed, fast forward and the speed shown are as in every other game.
  double rate = m_library.frame_rate(m_game);
  if (!(rate >= 1))
    rate = 60;
  m_cycle_rest += m_system.GetSystemTimers().GetTicksPerSecond() / rate;
  const s64 cycles = static_cast<s64>(m_cycle_rest);
  m_cycle_rest -= cycles;
  auto& core_timing = m_system.GetCoreTiming();
  core_timing.AdvanceWithoutEvents(cycles);
  m_system.GetPerfMetrics().CountVBlank();
  core_timing.Throttle(core_timing.GetTicks());

  Core::Callback_N64Frame(m_system);
}

void Game::OnLog(void*, int level, const char* text)
{
  if (level <= 1)
    ERROR_LOG_FMT(CORE, "N64: {}", text);
  else if (level == 2)
    WARN_LOG_FMT(CORE, "N64: {}", text);
  else
    INFO_LOG_FMT(CORE, "N64: {}", text);
}

void Game::OnAudio(void* user, const int16_t* stereo, size_t frames, uint32_t rate)
{
  static_cast<Game*>(user)->m_devices.audio(stereo, frames, rate);
}

int Game::OnReadPad(void* user, int port, BotoN64Pad* pad)
{
  if (port < 0 || port >= PADS)
    return 0;
  const Pad& from = static_cast<Game*>(user)->m_pads[port];
  *pad = from.state;
  return from.connected ? 1 : 0;
}

void Game::OnRumble(void* user, int port, int on)
{
  if (port < 0 || port >= PADS)
    return;
  Game* const game = static_cast<Game*>(user);
  if (std::exchange(game->m_pads[port].rumble, on != 0) != (on != 0))
    game->m_devices.rumble(port, on != 0);
}
}  // namespace N64
