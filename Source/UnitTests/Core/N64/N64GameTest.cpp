// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include "AudioCommon/Mixer.h"
#include "Common/ChunkFile.h"
#include "Common/CommonPaths.h"
#include "Common/Config/Config.h"
#include "Common/DynamicLibrary.h"
#include "Common/FileUtil.h"
#include "Common/IOFile.h"
#include "Core/AchievementManager.h"
#include "Core/ActionReplay.h"
#include "Core/Boot/Boot.h"
#include "Core/Config/AchievementSettings.h"
#include "Core/Config/MainSettings.h"
#include "Core/ConfigLoaders/BaseConfigLoader.h"
#include "Core/ConfigManager.h"
#include "Core/Core.h"
#include "Core/CoreTiming.h"
#include "Core/HW/CPU.h"
#include "Core/HW/GCPadEmu.h"
#include "Core/HW/SystemTimers.h"
#include "Core/N64/GameShark.h"
#include "Core/N64/N64Game.h"
#include "Core/N64/N64Library.h"
#include "Core/N64/ObjectCulling.h"
#include "Core/PowerPC/PowerPC.h"
#include "Core/System.h"
#include "DiscIO/N64Rom.h"
#include "InputCommon/GCPadStatus.h"
#include "UICommon/GameFile.h"
#include "UICommon/UICommon.h"

#include "FakeBotoN64.h"

using namespace std::chrono_literals;

namespace
{
std::string GetFakeFolder(const char* name)
{
  return File::GetExeDirectory() + DIR_SEP + name;
}

bool WaitFor(const std::function<bool()>& condition)
{
  const auto until = std::chrono::steady_clock::now() + 10s;
  while (!condition())
  {
    if (std::chrono::steady_clock::now() > until)
      return false;
    std::this_thread::sleep_for(1ms);
  }
  return true;
}

// An N64 game on a CPU thread of its own, with the stand-in for the library.
class N64Game : public testing::Test
{
protected:
  void SetUp() override
  {
    m_profile = File::CreateTempDir();
    ASSERT_FALSE(m_profile.empty());
    UICommon::SetUserDirectory(m_profile);
    Config::Init();
    SConfig::Init();
    Config::SetCurrent(Config::MAIN_TIME_TRACKING, false);

    std::string error;
    const std::array folders{GetFakeFolder("fake-n64")};
    ASSERT_TRUE(N64::LoadLibraryFrom(folders, &m_handle, &m_library, &error)) << error;
    FakeN64Control* (*get_control)() = nullptr;
    ASSERT_TRUE(m_handle.GetSymbol("fake_n64_control", &get_control));
    m_fake = get_control();

    Core::DeclareAsCPUThread();
    // A test before this one may have left some: the CPU registers its own.
    m_system.GetCoreTiming().UnregisterAllEvents();
    m_system.GetCPU().Init(PowerPC::CPUCore::Interpreter);
    m_system.GetSystemTimers().PreInit();
    m_system.GetCoreTiming().Init();
    Core::UndeclareAsCPUThread();
  }

  void TearDown() override
  {
    Core::DeclareAsCPUThread();
    m_system.GetCoreTiming().Shutdown();
    m_system.GetCPU().Shutdown();
    Core::UndeclareAsCPUThread();
    SConfig::Shutdown();
    Config::Shutdown();
    File::DeleteDirRecursively(m_profile);
  }

  N64::Devices MakeDevices()
  {
    return {.update_input = [this] { ++m_input_updates; },
            .read_pad =
                [this](int port, GCPadStatus* status) {
                  if (port != 0)
                    return false;
                  status->button = PAD_BUTTON_A;
                  return true;
                },
            .rumble =
                [this](int port, bool on) {
                  m_rumble_port = port;
                  m_rumble_on = on;
                  ++m_rumble_calls;
                },
            .audio =
                [this](const s16*, size_t count, u32 rate) {
                  m_samples += count;
                  m_rate = rate;
                },
            .is_immersive = [this] { return m_immersive.load(); }};
  }

  // Opens the game on the thread and runs it until the CPU stops.
  void Start()
  {
    m_thread = std::thread([this] {
      Core::DeclareAsCPUThread();
      std::vector<u8> rom{0x80, 0x37, 0x12, 0x40, 0, 0, 0, 0};
      if (!m_game_code.empty())
      {
        rom.resize(0x1000);
        std::ranges::copy(m_game_code, rom.begin() + 0x3B);
      }
      const std::unique_ptr<N64::Game> game =
          N64::Game::Open(m_system, m_library, MakeDevices(), nullptr, nullptr, rom,
                          m_profile + "/saves/", &m_error);
      if (!game)
        return;
      m_system.GetPowerPC().InjectExternalCPUCore(game.get());
      m_system.GetCPU().Run();
      m_system.GetPowerPC().InjectExternalCPUCore(nullptr);
      m_stopped_itself = game->HasStopped();
      m_error = game->GetError();
    });
  }

  void Stop()
  {
    m_system.GetCPU().Stop();
    m_thread.join();
  }

  Core::System& m_system = Core::System::GetInstance();
  std::string m_profile;
  std::string m_game_code;
  std::atomic<bool> m_immersive = false;
  Common::DynamicLibrary m_handle;
  N64::Library m_library;
  FakeN64Control* m_fake = nullptr;
  std::thread m_thread;

  std::string m_error;
  bool m_stopped_itself = false;
  std::atomic<int> m_input_updates{0};
  std::atomic<int> m_rumble_port{-1};
  std::atomic<bool> m_rumble_on{false};
  std::atomic<int> m_rumble_calls{0};
  std::atomic<size_t> m_samples{0};
  std::atomic<u32> m_rate{0};
};
}  // namespace

TEST_F(N64Game, RunsPausesGoesOnAndStops)
{
  auto& cpu = m_system.GetCPU();
  Start();
  ASSERT_TRUE(WaitFor([this] { return m_fake->opens == 1; }));
  // The CPU starts paused.
  EXPECT_EQ(m_fake->frames, 0);

  cpu.SetStepping(false);
  ASSERT_TRUE(WaitFor([this] { return m_fake->frames >= 5; }));
  EXPECT_EQ(m_fake->rom_start, 0x80371240u);
  EXPECT_EQ(m_fake->rom_size, 8u);
  EXPECT_EQ(m_fake->connected_at_open, 1);
  EXPECT_EQ(m_fake->connected[0], 1);
  EXPECT_EQ(m_fake->buttons[0], BOTO_N64_A);
  EXPECT_EQ(m_fake->connected[1], 0);
  EXPECT_EQ(m_rate, 32000u);

  // No frame after a pause, and no thread that has to be waited for.
  cpu.SetStepping(true);
  const int paused_at = m_fake->frames;
  std::this_thread::sleep_for(100ms);
  EXPECT_EQ(m_fake->frames, paused_at);
  EXPECT_GE(m_input_updates, paused_at);

  cpu.SetStepping(false);
  ASSERT_TRUE(WaitFor([&] { return m_fake->frames > paused_at + 5; }));

  Stop();
  EXPECT_EQ(m_fake->closes, 1);
  EXPECT_FALSE(m_fake->wrong_thread);
  EXPECT_FALSE(m_stopped_itself);
  EXPECT_EQ(m_error, "");
  // Its save was written.
  EXPECT_TRUE(File::Exists(m_profile + "/saves/fake.sav"));
}

TEST_F(N64Game, TimeGoesByTheGamesRate)
{
  // As fast as it goes: only the emulated time counts here.
  Config::SetCurrent(Config::MAIN_EMULATION_SPEED, 0.0f);
  m_fake->frame_rate = 50.0;
  const u64 start = m_system.GetCoreTiming().GetTicks();
  Start();
  m_system.GetCPU().SetStepping(false);
  ASSERT_TRUE(WaitFor([this] { return m_fake->frames >= 500; }));
  Stop();
  const double seconds = double(m_system.GetCoreTiming().GetTicks() - start) /
                         m_system.GetSystemTimers().GetTicksPerSecond();
  EXPECT_NEAR(seconds, m_fake->frames / 50.0, 0.001);
  // The rate of its sound changed on the way.
  EXPECT_EQ(m_rate, m_fake->frames > 300 && (m_fake->frames - 1) / 300 % 2 == 1 ? 22050u : 32000u);
}

TEST_F(N64Game, IsPaced)
{
  Config::SetCurrent(Config::MAIN_EMULATION_SPEED, 2.0f);
  Start();
  m_system.GetCPU().SetStepping(false);
  ASSERT_TRUE(WaitFor([this] { return m_fake->frames >= 10; }));
  const int from = m_fake->frames;
  const auto start = std::chrono::steady_clock::now();
  ASSERT_TRUE(WaitFor([&] { return m_fake->frames >= from + 60; }));
  // Half a second at twice the speed. A busy machine is only ever slower.
  EXPECT_GE(std::chrono::steady_clock::now() - start, 400ms);
  Stop();
}

TEST_F(N64Game, StoppedWhileItOpens)
{
  m_fake->open_ms = 200;
  Start();
  std::this_thread::sleep_for(50ms);
  Stop();
  EXPECT_EQ(m_fake->opens, 1);
  EXPECT_EQ(m_fake->frames, 0);
  EXPECT_EQ(m_fake->closes, 1);
}

TEST_F(N64Game, StatesAndReset)
{
  auto& cpu = m_system.GetCPU();
  auto& timing = m_system.GetCoreTiming();
  // On the game's thread, which stands still at a frame.
  const auto on_game = [&](std::function<void(N64::Game*)> job) {
    std::promise<void> done;
    cpu.PauseAndLock();
    cpu.AddCPUThreadJob([&] {
      job(N64::Game::GetCurrent());
      done.set_value();
    });
    cpu.RestoreStateAndUnlock(false);
    done.get_future().wait();
  };
  const auto run = [&](int frames) {
    const int from = m_fake->frames;
    cpu.SetStepping(false);
    const bool ran = WaitFor([&] { return m_fake->frames >= from + frames; });
    cpu.SetStepping(true);
    return ran;
  };
  std::vector<u8> state;
  const auto save = [&] {
    on_game([&](N64::Game* game) {
      u8* ptr = nullptr;
      PointerWrap measure(&ptr, 0, PointerWrap::Mode::Measure);
      game->DoState(measure);
      state.resize(ptr - static_cast<u8*>(nullptr));
      ptr = state.data();
      PointerWrap write(&ptr, state.size(), PointerWrap::Mode::Write);
      game->DoState(write);
      EXPECT_TRUE(write.IsWriteMode());
      EXPECT_EQ(ptr, state.data() + state.size());
    });
  };
  const auto load = [&](std::vector<u8> from) {
    bool loaded = false;
    on_game([&](N64::Game* game) {
      u8* ptr = from.data();
      PointerWrap read(&ptr, from.size(), PointerWrap::Mode::Read);
      game->DoState(read);
      loaded = read.IsReadMode();
    });
    return loaded;
  };

  Config::SetCurrent(Config::MAIN_EMULATION_SPEED, 0.0f);
  EXPECT_EQ(N64::Game::GetCurrent(), nullptr);
  Start();
  ASSERT_TRUE(run(20));
  const int frame = m_fake->frame;
  const u64 ticks = timing.GetTicks();
  save();
  ASSERT_TRUE(run(20));
  EXPECT_TRUE(load(state));
  EXPECT_EQ(m_fake->frame, frame);
  EXPECT_EQ(timing.GetTicks(), ticks);

  // Whatever is wrong with a state, the game goes on where it was.
  ASSERT_TRUE(run(20));
  const int later = m_fake->frame;
  const u64 later_ticks = timing.GetTicks();
  for (size_t i = 0; i < state.size(); ++i)
  {
    std::vector<u8> damaged = state;
    damaged[i] ^= 0x41;
    ASSERT_FALSE(load(damaged)) << i;
    ASSERT_FALSE(load({state.begin(), state.begin() + i})) << i;
  }
  m_fake->game = 2;
  EXPECT_FALSE(load(state));
  EXPECT_EQ(m_fake->frame, later);
  EXPECT_EQ(timing.GetTicks(), later_ticks);
  m_fake->game = 1;
  EXPECT_TRUE(load(state));
  EXPECT_EQ(m_fake->frame, frame);

  on_game([](N64::Game* game) {
    std::array<u8, 4> bytes{};
    EXPECT_EQ(game->ReadMemory(2, bytes.data(), 4), 4u);
    EXPECT_EQ(bytes, (std::array<u8, 4>{3, 4, 5, 6}));
    EXPECT_EQ(game->ReadMemory(62, bytes.data(), 4), 2u);
    EXPECT_EQ(game->ReadMemory(64, bytes.data(), 4), 0u);
    game->Reset();
  });
  EXPECT_EQ(m_fake->resets, 1);
  EXPECT_EQ(m_fake->frame, 0);
  ASSERT_TRUE(run(5));

  Stop();
  EXPECT_FALSE(m_fake->wrong_thread);
  EXPECT_EQ(N64::Game::GetCurrent(), nullptr);
}

TEST_F(N64Game, CheatsChangeWhileItRuns)
{
  Config::SetCurrent(Config::MAIN_EMULATION_SPEED, 0.0f);
  Config::SetCurrent(Config::MAIN_ENABLE_CHEATS, true);
  const std::string id = SConfig::GetInstance().GetGameID();
  const u16 revision = SConfig::GetInstance().GetRevision();
  std::vector<ActionReplay::ARCode> codes(2);
  codes[0].name = "On";
  codes[0].enabled = codes[0].user_defined = codes[1].user_defined = true;
  codes[1].name = "Off";
  const std::vector<std::string> on{"801DAE8B 0002"};
  const std::vector<std::string> off{"D0000010 0020", "81000020 ???? 0001:\"One\",0002:\"Two\""};
  ASSERT_FALSE(GameShark::ParseLines(on, &codes[0]));
  ASSERT_FALSE(GameShark::ParseLines(off, &codes[1]));
  File::CreateFullPath(File::GetUserPath(D_GAMESETTINGS_IDX));
  ASSERT_TRUE(GameShark::SaveGameCodes(id, codes));

  // The one that is on is there before the first frame.
  Start();
  m_system.GetCPU().SetStepping(false);
  ASSERT_TRUE(WaitFor([this] { return m_fake->frames >= 1; }));
  EXPECT_EQ(m_fake->cheats, 1);
  EXPECT_EQ(m_fake->cheat_address, 0x801DAE8Bu);
  EXPECT_EQ(m_fake->cheat_value, 2u);
  const int from = m_fake->frames;
  ASSERT_TRUE(WaitFor([&] { return m_fake->frames >= from + 20; }));
  EXPECT_EQ(m_fake->cheat_calls, 1);

  // As the pages do.
  codes[1].enabled = true;
  GameShark::SetChoice(&codes[1], 1);
  ActionReplay::ApplyCodes(codes, id, revision);
  ASSERT_TRUE(WaitFor([this] { return m_fake->cheats == 2; }));
  EXPECT_EQ(m_fake->cheat_lines, 3);
  EXPECT_EQ(m_fake->cheat_value, 2u);
  codes[0].enabled = codes[1].enabled = false;
  ActionReplay::ApplyCodes(codes, id, revision);
  EXPECT_TRUE(WaitFor([this] { return m_fake->cheats == 0; }));

  // All of them off and on again, as the file has them.
  ActionReplay::ApplyCodes({}, id, revision);
  Config::SetCurrent(Config::MAIN_ENABLE_CHEATS, false);
  const int calls = m_fake->cheat_calls;
  std::this_thread::sleep_for(20ms);
  EXPECT_EQ(m_fake->cheat_calls, calls);
  Config::SetCurrent(Config::MAIN_ENABLE_CHEATS, true);
  EXPECT_TRUE(WaitFor([this] { return m_fake->cheats == 1; }));
  Config::SetCurrent(Config::MAIN_ENABLE_CHEATS, false);
  EXPECT_TRUE(WaitFor([this] { return m_fake->cheats == 0; }));
  Stop();
  EXPECT_FALSE(m_fake->wrong_thread);
}

namespace
{
// The start of Super Mario 64's check, as the console has it at `at`.
void PutMarioCheck(u8* memory, size_t at)
{
  constexpr std::array<u32, 8> words{0x848E0002, 0x31CF0010, 0x11E00003, 0x00000000,
                                     0x10000071, 0x00001025, 0x8C980014, 0xAFB80008};
  std::memcpy(memory + at, words.data(), sizeof(words));
}
}  // namespace

TEST(N64ObjectCulling, IsFoundWhereTheGameHasIt)
{
  std::vector<u8> memory(0x400000);
  EXPECT_TRUE(N64::FindObjectCulling("NSME", memory).empty());
  PutMarioCheck(memory.data(), 0x27D51C);
  EXPECT_TRUE(N64::FindObjectCulling("NZLE", memory).empty());
  const std::vector<BotoN64Code> code = N64::FindObjectCulling("NSME", memory);
  ASSERT_EQ(code.size(), 4u);
  EXPECT_EQ(code[0].address, 0x8127D534u);
  EXPECT_EQ(code[0].value, 0x1000u);
  EXPECT_EQ(code[1].address, 0x8127D536u);
  EXPECT_EQ(code[1].value, 0x006Fu);
  EXPECT_EQ(code[2].address, 0x8127D538u);
  EXPECT_EQ(code[2].value, 0x2402u);
  EXPECT_EQ(code[3].address, 0x8127D53Au);
  EXPECT_EQ(code[3].value, 0x0001u);

  // From a state that was saved with it.
  constexpr std::array<u32, 2> yes{0x1000006F, 0x24020001};
  std::memcpy(memory.data() + 0x27D534, yes.data(), sizeof(yes));
  EXPECT_EQ(N64::FindObjectCulling("NSMJ", memory).size(), 4u);
  // Another check there.
  memory[0x27D534] ^= 1;
  EXPECT_TRUE(N64::FindObjectCulling("NSME", memory).empty());
}

// Arguably Better Edition and its widescreen version differ in one address.
TEST(N64ObjectCulling, IsFoundInOptimizedMods)
{
  std::vector<u8> memory(0x400000);
  std::array<u32, 9> words{0x848E0002, 0x3C188030, 0x31CF0010, 0x11E00003, 0x00000000,
                           0x03E00008, 0x00001025, 0x8F182B88, 0x3C013F00};
  for (const u32 load : {0x8F182B88u, 0x8F182C68u})
  {
    words[7] = load;
    std::memcpy(memory.data() + 0x2715C4, words.data(), sizeof(words));
    const std::vector<BotoN64Code> code = N64::FindObjectCulling("NSME", memory);
    ASSERT_EQ(code.size(), 4u);
    EXPECT_EQ(code[0].address, 0x812715E0u);
    EXPECT_EQ(code[0].value, 0x03E0u);
    EXPECT_EQ(code[1].value, 0x0008u);
    EXPECT_EQ(code[2].address, 0x812715E4u);
    EXPECT_EQ(code[2].value, 0x2402u);
    EXPECT_EQ(code[3].value, 0x0001u);
  }
  constexpr std::array<u32, 2> yes{0x03E00008, 0x24020001};
  std::memcpy(memory.data() + 0x2715E0, yes.data(), sizeof(yes));
  EXPECT_EQ(N64::FindObjectCulling("NSME", memory).size(), 4u);
  memory[0x2715E3] ^= 1;
  EXPECT_TRUE(N64::FindObjectCulling("NSME", memory).empty());
}

TEST_F(N64Game, DrawsAllObjectsInImmersiveOnly)
{
  Config::SetCurrent(Config::MAIN_EMULATION_SPEED, 0.0f);
  Config::SetCurrent(Config::MAIN_ENABLE_CHEATS, false);
  m_game_code = "NSME";
  PutMarioCheck(m_fake->memory, 0x10);
  Start();
  m_system.GetCPU().SetStepping(false);
  ASSERT_TRUE(WaitFor([this] { return m_fake->frames >= 20; }));
  EXPECT_EQ(m_fake->cheat_calls, 0);
  m_immersive = true;
  EXPECT_TRUE(WaitFor([this] { return m_fake->cheats == 1; }));
  EXPECT_EQ(m_fake->cheat_lines, 4);
  EXPECT_EQ(m_fake->cheat_calls, 1);
  m_immersive = false;
  EXPECT_TRUE(WaitFor([this] { return m_fake->cheats == 0; }));
  Stop();
}

#ifdef USE_RETRO_ACHIEVEMENTS
TEST_F(N64Game, HardcoreRefusesCheats)
{
  Config::SetCurrent(Config::MAIN_EMULATION_SPEED, 0.0f);
  Config::SetCurrent(Config::MAIN_ENABLE_CHEATS, true);
  // It changes some of the player's settings.
  Config::AddLayer(ConfigLoaders::GenerateBaseConfigLoader());
  // No account: nothing is asked of the server.
  Config::SetCurrent(Config::RA_ENABLED, true);
  Config::SetCurrent(Config::RA_HARDCORE_ENABLED, true);
  auto& achievements = AchievementManager::GetInstance();
  achievements.Init(nullptr);
  ASSERT_TRUE(achievements.IsHardcoreModeActive());

  const std::string id = SConfig::GetInstance().GetGameID();
  std::vector<ActionReplay::ARCode> codes(1);
  codes[0].name = "On";
  codes[0].enabled = codes[0].user_defined = true;
  const std::vector<std::string> lines{"801DAE8B 0002"};
  ASSERT_FALSE(GameShark::ParseLines(lines, &codes[0]));
  File::CreateFullPath(File::GetUserPath(D_GAMESETTINGS_IDX));
  ASSERT_TRUE(GameShark::SaveGameCodes(id, codes));
  // Immersive's own code is refused with the player's.
  m_game_code = "NSME";
  PutMarioCheck(m_fake->memory, 0x10);
  m_immersive = true;

  Start();
  m_system.GetCPU().SetStepping(false);
  ASSERT_TRUE(WaitFor([this] { return m_fake->frames >= 5; }));
  EXPECT_EQ(m_fake->cheats, 0);
  ActionReplay::ApplyCodes(codes, id, SConfig::GetInstance().GetRevision());
  int from = m_fake->frames;
  ASSERT_TRUE(WaitFor([&] { return m_fake->frames >= from + 5; }));
  EXPECT_EQ(m_fake->cheats, 0);

  // Switched off and on while the game runs.
  Config::SetCurrent(Config::RA_HARDCORE_ENABLED, false);
  EXPECT_TRUE(WaitFor([this] { return m_fake->cheats == 2; }));
  Config::SetCurrent(Config::RA_HARDCORE_ENABLED, true);
  EXPECT_TRUE(WaitFor([this] { return m_fake->cheats == 0; }));
  Stop();
  achievements.Shutdown();
}
#endif

TEST_F(N64Game, StopsByItself)
{
  m_fake->stop_after = 3;
  Start();
  m_system.GetCPU().SetStepping(false);
  ASSERT_TRUE(WaitFor([this] {
    return m_fake->frames == 3 && m_system.GetCPU().GetState() == CPU::State::Stepping;
  }));
  Stop();
  EXPECT_TRUE(m_stopped_itself);
  EXPECT_EQ(m_error, "stopped by the test");
  EXPECT_EQ(m_fake->closes, 1);
}

TEST_F(N64Game, DoesNotOpen)
{
  m_fake->refuse_open = true;
  Start();
  m_thread.join();
  EXPECT_NE(m_error.find("refused by the test"), std::string::npos) << m_error;
  EXPECT_EQ(m_fake->opens, 0);
  EXPECT_EQ(m_fake->closes, 0);
}

TEST_F(N64Game, RumbleGoesOnAfterAPause)
{
  auto& cpu = m_system.GetCPU();
  m_fake->rumble_port = 2;
  Start();
  cpu.SetStepping(false);
  ASSERT_TRUE(WaitFor([this] { return m_rumble_on.load(); }));
  EXPECT_EQ(m_rumble_port, 2);
  // Core resets the motors as it pauses. The game does not say again that they are on.
  cpu.SetStepping(true);
  m_rumble_on = false;
  cpu.SetStepping(false);
  EXPECT_TRUE(WaitFor([this] { return m_rumble_on.load(); }));
  m_fake->rumble_port = -1;
  EXPECT_TRUE(WaitFor([this] { return !m_rumble_on.load(); }));
  EXPECT_EQ(m_rumble_calls, 3);
  Stop();
}

TEST(N64Library, MissingAndOtherVersion)
{
  Common::DynamicLibrary handle;
  N64::Library library;
  std::string error;
  const std::string name = Common::DynamicLibrary::GetVersionedFilename("boto-n64");

  const std::array nowhere{GetFakeFolder("no-such-folder")};
  EXPECT_FALSE(N64::LoadLibraryFrom(nowhere, &handle, &library, &error));
  EXPECT_NE(error.find(name), std::string::npos) << error;

  const std::array other{GetFakeFolder("fake-n64-other"), GetFakeFolder("fake-n64")};
  std::string other_error;
  EXPECT_FALSE(N64::LoadLibraryFrom(other, &handle, &library, &other_error));
  EXPECT_NE(other_error.find(name), std::string::npos) << other_error;
  EXPECT_NE(other_error, error);
  EXPECT_FALSE(handle.IsOpen());
  EXPECT_EQ(library.open, nullptr);

  // A file that is no library.
  const std::string folder = File::CreateTempDir();
  ASSERT_TRUE(File::WriteStringToFile(folder + DIR_SEP + name, "not a library"));
  const std::array broken{folder};
  EXPECT_FALSE(N64::LoadLibraryFrom(broken, &handle, &library, &error));
  EXPECT_FALSE(handle.IsOpen());
  File::DeleteDirRecursively(folder);

  // The first folder that has it.
  const std::array second{GetFakeFolder("no-such-folder"), GetFakeFolder("fake-n64")};
  EXPECT_TRUE(N64::LoadLibraryFrom(second, &handle, &library, &error)) << error;
  EXPECT_NE(library.run_frame, nullptr);
}

TEST(N64Library, FolderWithOtherLetters)
{
  const std::string name = Common::DynamicLibrary::GetVersionedFilename("boto-n64");
  const std::string temporary = File::CreateTempDir();
  const std::array folder{temporary + DIR_SEP "J\u00f6rg \u00e9 \u65e5\u672c"};
  ASSERT_TRUE(File::CreateDir(folder[0]));
  ASSERT_TRUE(File::CopyRegularFile(GetFakeFolder("fake-n64") + DIR_SEP + name,
                                    folder[0] + DIR_SEP + name));
  {
    Common::DynamicLibrary handle;
    N64::Library library;
    std::string error;
    EXPECT_TRUE(N64::LoadLibraryFrom(folder, &handle, &library, &error)) << error;
  }
  File::DeleteDirRecursively(temporary);
}

TEST(N64Pad, Buttons)
{
  EXPECT_EQ(N64::ConvertPad({}).buttons, 0);
  for (const auto& [from, to] :
       std::vector<std::pair<u16, u16>>{{PAD_BUTTON_A, BOTO_N64_A},
                                        {PAD_BUTTON_B, BOTO_N64_B},
                                        {PAD_BUTTON_START, BOTO_N64_START},
                                        {PAD_TRIGGER_Z, BOTO_N64_Z},
                                        {PAD_TRIGGER_L, BOTO_N64_L},
                                        {PAD_TRIGGER_R, BOTO_N64_R},
                                        {PAD_BUTTON_LEFT, BOTO_N64_DPAD_L},
                                        {PAD_BUTTON_RIGHT, BOTO_N64_DPAD_R},
                                        {PAD_BUTTON_UP, BOTO_N64_DPAD_U},
                                        {PAD_BUTTON_DOWN, BOTO_N64_DPAD_D},
                                        {PAD_BUTTON_X, 0},
                                        {PAD_BUTTON_Y, 0}})
  {
    GCPadStatus status;
    status.button = from;
    EXPECT_EQ(N64::ConvertPad(status).buttons, to) << from;
  }
  GCPadStatus status;
  status.triggerLeft = 0xFF;
  status.triggerRight = 0x20;
  EXPECT_EQ(N64::ConvertPad(status).buttons, BOTO_N64_L);
}

TEST(N64Pad, Stick)
{
  const auto stick = [](int x, int y) {
    GCPadStatus status;
    status.stickX = static_cast<u8>(GCPadStatus::MAIN_STICK_CENTER_X + x);
    status.stickY = static_cast<u8>(GCPadStatus::MAIN_STICK_CENTER_Y + y);
    const BotoN64Pad pad = N64::ConvertPad(status);
    return std::pair<int, int>(pad.stick_x, pad.stick_y);
  };
  // The gate, which is how far a mapped stick goes, is the N64's whole way.
  const int gate =
      static_cast<int>(std::lround(GCPad::MAIN_STICK_GATE_RADIUS * GCPadStatus::MAIN_STICK_RADIUS));
  EXPECT_EQ(stick(0, 0), std::pair(0, 0));
  EXPECT_EQ(stick(gate, 0), std::pair(80, 0));
  EXPECT_EQ(stick(-gate, gate), std::pair(-80, 80));
  EXPECT_EQ(stick(gate / 2, 0), std::pair(40, 0));
  // Without the gate, never more.
  EXPECT_EQ(stick(127, -128), std::pair(80, -80));
}

TEST(N64Pad, CButtons)
{
  const auto c_stick = [](double angle, double way) {
    GCPadStatus status;
    const double radius = GCPad::C_STICK_GATE_RADIUS * GCPadStatus::C_STICK_RADIUS * way;
    constexpr double DEGREE = 3.14159265358979 / 180;
    status.substickX = static_cast<u8>(std::lround(128 + radius * std::cos(angle * DEGREE)));
    status.substickY = static_cast<u8>(std::lround(128 + radius * std::sin(angle * DEGREE)));
    return N64::ConvertPad(status).buttons;
  };
  EXPECT_EQ(c_stick(0, 1), BOTO_N64_C_R);
  EXPECT_EQ(c_stick(90, 1), BOTO_N64_C_U);
  EXPECT_EQ(c_stick(180, 1), BOTO_N64_C_L);
  EXPECT_EQ(c_stick(270, 1), BOTO_N64_C_D);
  EXPECT_EQ(c_stick(45, 1), BOTO_N64_C_R | BOTO_N64_C_U);
  EXPECT_EQ(c_stick(20, 1), BOTO_N64_C_R);
  EXPECT_EQ(c_stick(0, 0.4), 0);
}

TEST(N64Sound, GoesThroughTheMixer)
{
  Config::Init();
  {
    constexpr u32 OUTPUT_RATE = 48000;
    const auto mixer = std::make_unique<Mixer>(OUTPUT_RATE);
    // How often the output changes its sign in a second of a tone pushed at a rate.
    const auto crossings = [&mixer](u32 rate, double frequency) {
      int count = 0;
      double phase = 0;
      bool positive = true;
      // The first half second is what was in the queue.
      for (int frame = 0; frame < 90; ++frame)
      {
        std::vector<s16> in(rate / 60 * 2);
        for (size_t i = 0; i < in.size(); i += 2)
        {
          phase += frequency / rate;
          in[i] = in[i + 1] = static_cast<s16>(8000 * std::sin(phase * 6.283185307));
        }
        mixer->PushN64Samples(in.data(), in.size() / 2, rate);
        std::array<s16, OUTPUT_RATE / 60 * 2> out;
        mixer->Mix(out.data(), out.size() / 2);
        for (size_t i = 0; frame >= 30 && i < out.size(); i += 2)
        {
          if (std::abs(out[i]) > 500 && (out[i] > 0) != positive)
          {
            positive = !positive;
            ++count;
          }
        }
      }
      return count;
    };
    EXPECT_NEAR(crossings(32000, 440), 880, 30);
    // The same tone after the game changed its rate.
    EXPECT_NEAR(crossings(22050, 440), 880, 30);
  }
  Config::Shutdown();
}

TEST(N64Boot, FileToListAndBoot)
{
  const std::string folder = File::CreateTempDir();
  ASSERT_FALSE(folder.empty());
  const std::string path = folder + "/Made Up (Europe) (Rev 1).z64";
  std::vector<u8> rom(0x1000);
  const std::array<u8, 4> magic{0x80, 0x37, 0x12, 0x40};
  std::ranges::copy(magic, rom.begin());
  std::ranges::copy(std::string_view("MADE UP             "), rom.begin() + 0x20);
  std::ranges::copy(std::string_view("NZZP\x01"), rom.begin() + 0x3B);
  ASSERT_TRUE(File::IOFile(path, "wb").WriteBytes(rom.data(), rom.size()));

  const UICommon::GameFile game(path);
  ASSERT_TRUE(game.IsValid());
  EXPECT_EQ(game.GetPlatform(), DiscIO::Platform::N64);
  EXPECT_EQ(game.GetGameID(), "NZZP");
  EXPECT_EQ(game.GetGameTDBID(), "");
  EXPECT_EQ(game.GetInternalName(), "MADE UP");
  EXPECT_EQ(game.GetName(UICommon::GameFile::Variant::LongAndNotCustom), "Made Up");
  EXPECT_EQ(game.GetRegion(), DiscIO::Region::PAL);
  EXPECT_EQ(game.GetRevision(), 1);
  EXPECT_EQ(game.GetFileSize(), rom.size());
  EXPECT_EQ(game.GetFileFormatName(), "Z64");
  EXPECT_FALSE(game.ShouldAllowConversion());

  const std::unique_ptr<BootParameters> boot = BootParameters::GenerateFromFile(path);
  ASSERT_TRUE(boot);
  const auto* const n64 = std::get_if<BootParameters::N64>(&boot->parameters);
  ASSERT_TRUE(n64);
  EXPECT_EQ(n64->path, path);
  EXPECT_EQ(n64->rom.game_code, "NZZP");

  // Two games with one code have their own saves.
  DiscIO::N64Rom hack = n64->rom;
  hack.crc1 ^= 1;
  EXPECT_NE(N64::GetSaveDirectory(hack), N64::GetSaveDirectory(n64->rom));

  // A broken file is in no list.
  std::ranges::fill(rom, 0);
  ASSERT_TRUE(File::IOFile(path, "wb").WriteBytes(rom.data(), rom.size()));
  EXPECT_FALSE(UICommon::GameFile(path).IsValid());
  File::DeleteDirRecursively(folder);
}
