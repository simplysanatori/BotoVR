// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/N64/N64Game.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <utility>
#include <vector>

#include <fmt/format.h>

#include "AudioCommon/Mixer.h"
#include "AudioCommon/SoundStream.h"

#include "Common/ChunkFile.h"
#include "Common/CommonPaths.h"
#include "Common/FileUtil.h"
#include "Common/Hash.h"
#include "Common/Logging/Log.h"
#include "Common/MsgHandler.h"

#include "Core/AchievementManager.h"
#include "Core/ActionReplay.h"
#include "Core/CPUThreadConfigCallback.h"
#include "Core/Config/MainSettings.h"
#include "Core/ConfigManager.h"
#include "Core/Core.h"
#include "Core/CoreTiming.h"
#include "Core/GameMods/N64Codes.h"
#include "Core/HW/CPU.h"
#include "Core/HW/GCPad.h"
#include "Core/HW/GCPadEmu.h"
#include "Core/HW/SI/SI_Device.h"
#include "Core/HW/SI/SI_DeviceGCController.h"
#include "Core/HW/SystemTimers.h"
#include "Core/N64/GameShark.h"
#include "Core/N64/ObjectCulling.h"
#include "Core/System.h"

#include "DiscIO/N64Rom.h"

#include "InputCommon/ControllerInterface/ControllerInterface.h"
#include "InputCommon/GCAdapter.h"
#include "InputCommon/GCPadStatus.h"

#include "VideoCommon/N64Picture.h"
#include "VideoCommon/OnScreenDisplay.h"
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
// More than any state has: a damaged file must not ask for all of the memory.
constexpr u64 MAX_STATE_SIZE = 64 * 1024 * 1024;
constexpr char DAMAGED_STATE[] = "The state is damaged";

std::atomic<Game*> s_current{nullptr};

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
  // Only Immersive is drawn for every refresh.
  devices.is_immersive = N64Video::WantsEveryRefresh;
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
  if (rom.size() >= DiscIO::N64_HEADER_SIZE)
  {
    if (const auto header = DiscIO::ParseN64Header(rom.first(DiscIO::N64_HEADER_SIZE), rom.size()))
      game->m_game_code = header->game_code;
  }
  s_current = game.get();
  return game;
}

Game* Game::GetCurrent()
{
  return s_current;
}

Game::~Game()
{
  if (s_current == this)
    s_current = nullptr;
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

// Boto's part (the clock, the achievements) and the console's, each with a hash: a damaged state is
// refused before anything has changed.
void Game::DoState(PointerWrap& p)
{
  std::vector<u8> own;
  const auto do_own = [&](PointerWrap::Mode mode) {
    u8* ptr = own.data();
    PointerWrap wrap(&ptr, own.size(), mode);
    m_system.GetCoreTiming().DoState(wrap);
#ifdef USE_RETRO_ACHIEVEMENTS
    AchievementManager::GetInstance().DoState(wrap);
#endif
    if (mode == PointerWrap::Mode::Measure)
      own.resize(ptr - own.data());
    return wrap.IsWriteMode();
  };
  if (!p.IsReadMode())
  {
    do_own(PointerWrap::Mode::Measure);
    if (!do_own(PointerWrap::Mode::Write))
    {
      p.SetMeasureMode();
      return;
    }
  }
  u32 own_size = static_cast<u32>(own.size());
  u32 own_hash = Common::ComputeCRC32(own.data(), own.size());
  u64 size = p.IsReadMode() ? 0 : m_library.save_state(m_game, nullptr, 0);
  p.Do(own_size);
  p.Do(own_hash);
  p.Do(size);
  if (size == 0 || size > MAX_STATE_SIZE || own_size > MAX_STATE_SIZE)
  {
    if (p.IsReadMode())
      OSD::AddMessage(DAMAGED_STATE, OSD::Duration::NORMAL);
    p.SetMeasureMode();
    return;
  }

  own.resize(own_size);
  p.DoArray(own.data(), own_size);
  std::vector<u8> state(size);
  if (p.IsWriteMode() && m_library.save_state(m_game, state.data(), size) != size)
  {
    p.SetMeasureMode();
    return;
  }
  const bool reads = p.IsReadMode();
  p.DoArray(state.data(), static_cast<u32>(size));
  if (!reads)
    return;

  // Not the mode when the file ends too early.
  const int result = p.IsReadMode() && own_hash == Common::ComputeCRC32(own.data(), own_size) ?
                         m_library.load_state(m_game, state.data(), size) :
                         BOTO_N64_STATE_DAMAGED;
  if (result == BOTO_N64_STATE_LOADED)
  {
    do_own(PointerWrap::Mode::Read);
    return;
  }
  ERROR_LOG_FMT(CORE, "N64: the state was refused: {}", result);
  if (result == BOTO_N64_STATE_OTHER_GAME)
    OSD::AddMessage("The state is from another version of this game", OSD::Duration::NORMAL);
  else if (result == BOTO_N64_STATE_OTHER_VERSION)
    OSD::AddMessage("The state is from another version of Boto VR", OSD::Duration::NORMAL);
  else if (result == BOTO_N64_STATE_DAMAGED)
    OSD::AddMessage(DAMAGED_STATE, OSD::Duration::NORMAL);
  p.SetMeasureMode();
}

u32 Game::ReadMemory(u32 address, u8* buffer, u32 size) const
{
  size_t memory_size = 0;
  const u8* const memory = static_cast<const u8*>(m_library.memory(m_game, &memory_size));
  if (!memory || address >= memory_size)
    return 0;
  const u32 count = static_cast<u32>(std::min<size_t>(size, memory_size - address));
  std::memcpy(buffer, memory + address, count);
  return count;
}

void Game::Reset()
{
  if (!m_library.reset(m_game))
    WARN_LOG_FMT(CORE, "N64: the game can't be reset now");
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

// Not in hardcore, which allows no change to the game.
bool Game::WantsAllObjects()
{
  if (!HasObjectCulling(m_game_code) || !m_devices.is_immersive || !m_devices.is_immersive() ||
      AchievementManager::GetInstance().IsHardcoreModeActive())
  {
    return false;
  }
  // The game loads its code as it starts.
  if (m_all_objects.empty() && --m_next_search < 0)
  {
    m_next_search = 60;
    size_t size = 0;
    if (const u8* const memory = static_cast<const u8*>(m_library.memory(m_game, &size)))
      m_all_objects = FindObjectCulling(m_game_code, {memory, size});
  }
  return !m_all_objects.empty();
}

// The pages change the list on their own threads, with ActionReplay::ApplyCodes, which also leaves
// out what hardcore doesn't allow. The library gets it here, between two frames.
void Game::UpdateCheats()
{
  const bool on = !m_no_players_cheats && Config::AreCheatsEnabled();
  const bool hardcore = on && AchievementManager::GetInstance().IsHardcoreModeActive();
  if (on && (!m_cheats_on || hardcore != m_hardcore))
  {
    const SConfig& config = SConfig::GetInstance();
    const std::string game_id = config.GetGameID();
    ActionReplay::ApplyCodes(GameShark::LoadGameCodes(config.GetModsID(), config.GetRevision()),
                             game_id, config.GetRevision());
  }
  const bool was_on = std::exchange(m_cheats_on, on);
  m_hardcore = hardcore;

  const u32 serial = ActionReplay::GetActiveSerial();
  const bool all_objects = WantsAllObjects();
  if (was_on == on && (!on || serial == m_cheats_serial) && all_objects == m_all_objects_on)
    return;
  const std::vector<ActionReplay::ARCode> active =
      on ? ActionReplay::GetActiveCodes() : std::vector<ActionReplay::ARCode>{};
  std::vector<std::vector<BotoN64Code>> lines;
  float aspect = 0.0f;
  for (const ActionReplay::ARCode& code : active)
  {
    aspect = std::max(aspect, GameMods::GetN64CodeAspect(code.name));
    auto& to = lines.emplace_back();
    for (const ActionReplay::AREntry& op : code.ops)
      to.push_back({op.cmd_addr, op.value});
  }
  std::vector<BotoN64Cheat> cheats;
  for (const auto& code : lines)
    cheats.push_back({code.data(), code.size()});
  const size_t players = cheats.size();
  if (all_objects)
    cheats.push_back({m_all_objects.data(), m_all_objects.size()});
  // Such a code squeezes the picture, for a television that widens it.
  N64Video::SetAspect(aspect);
  m_all_objects_on = all_objects;
  m_cheats_serial = serial;
  if (cheats.empty() && !m_has_cheats)
    return;
  if (!m_library.set_cheats(m_game, cheats.data(), cheats.size()))
    WARN_LOG_FMT(CORE, "N64: the cheats could not all be switched on");
  m_has_cheats = !cheats.empty();
  INFO_LOG_FMT(CORE, "N64: {} cheats are on, objects outside the game's view {}", players,
               all_objects ? "drawn" : "left to the game");
  if (players != 0 && !was_on)
    OSD::AddMessage(fmt::format("{} cheat(s) enabled", players), OSD::Duration::NORMAL);
}

void Game::RunFrame()
{
  CPUThreadConfigCallback::CheckForConfigChanges();
  UpdateCheats();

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
  N64Video::OnFrame();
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
