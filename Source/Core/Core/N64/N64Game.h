// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include <boto/boto_n64.h>

#include "Common/CommonTypes.h"
#include "Core/N64/N64Library.h"
#include "Core/PowerPC/CPUCoreBase.h"

class PointerWrap;
struct GCPadStatus;

namespace Core
{
class System;
}
namespace DiscIO
{
struct N64Rom;
}

namespace N64
{
constexpr int PADS = 4;

// The N64 pad has these on the GameCube pad: A, B, Start, Z, L, R, the D-pad and the stick are
// themselves, and the C stick is the four C buttons.
BotoN64Pad ConvertPad(const GCPadStatus& status);

// What a game gets from the rest of Boto. Everything runs on the CPU thread.
struct Devices
{
  std::function<void()> update_input;               // once a frame, before the pads are read
  std::function<bool(int, GCPadStatus*)> read_pad;  // false: nothing plugged in
  std::function<void(int, bool)> rumble;
  std::function<void(const s16*, size_t, u32)> audio;  // stereo, how many of each, the rate
  std::function<bool()> is_immersive;                  // may be empty: no
};
// The GameCube pads as they are set up, and Boto's mixer.
Devices GetDevices(Core::System& system);

// Where a game's own saves are. By the header's checksums too: a hack has its game's code, and the
// two must not share a save.
std::string GetSaveDirectory(const DiscIO::N64Rom& rom);

// A game in the library, run in place of the PowerPC (as the FIFO player is). Opened, run and
// closed on the CPU thread.
class Game final : public CPUCoreBase
{
public:
  // Null: `error` is for the player.
  static std::unique_ptr<Game> Open(Core::System& system, const Library& library, Devices devices,
                                    const BotoN64Vulkan* vulkan, const BotoN64Video* video,
                                    std::span<const u8> rom, const std::string& save_directory,
                                    std::string* error);
  // Writes the saves.
  ~Game() override;
  Game(const Game&) = delete;
  Game& operator=(const Game&) = delete;

  // The one that is open, or null. For the CPU thread, or while it is paused.
  static Game* GetCurrent();

  // The whole console. A state that is refused, which it says why, changes nothing.
  void DoState(PointerWrap& p);
  // As it lies in the emulator, each word of the console with its bytes turned around: what
  // RetroAchievements' sets for the N64 are made with. How many bytes there were.
  u32 ReadMemory(u32 address, u8* buffer, u32 size) const;
  // The console's reset button.
  void Reset();

  // For a mod that is a patch of the game: the player's codes are for the original's addresses.
  void LeaveOutPlayersCheats() { m_no_players_cheats = true; }

  // Set once the game stopped by itself.
  bool HasStopped() const { return m_stopped; }
  // Why, or empty.
  const std::string& GetError() const { return m_error; }

  bool Init() override { return true; }
  void Shutdown() override {}
  void ClearCache() override {}
  // One frame after the other, as long as the CPU state is Running.
  void Run() override;
  void SingleStep() override;
  const char* GetName() const override { return "N64"; }

private:
  Game(Core::System& system, const Library& library, Devices devices);

  void ReadPads();
  bool WantsAllObjects();
  void UpdateCheats();
  void RunFrame();

  static void OnLog(void* user, int level, const char* text);
  static void OnAudio(void* user, const int16_t* stereo, size_t frames, uint32_t rate);
  static int OnReadPad(void* user, int port, BotoN64Pad* pad);
  static void OnRumble(void* user, int port, int on);

  Core::System& m_system;
  Library m_library;
  Devices m_devices;
  BotoN64* m_game = nullptr;

  struct Pad
  {
    bool connected = false;
    BotoN64Pad state{};
    bool rumble = false;
  };
  std::array<Pad, PADS> m_pads;

  // The player's codes are read from the files when the first of these goes on or the second
  // changes.
  bool m_no_players_cheats = false;
  bool m_cheats_on = false;
  bool m_hardcore = false;
  u32 m_cheats_serial = 0;
  bool m_has_cheats = false;  // in the library

  // Objects outside the game's own view, for Immersive (ObjectCulling.h).
  std::string m_game_code;
  std::vector<BotoN64Code> m_all_objects;
  bool m_all_objects_on = false;  // in the library
  int m_next_search = 0;          // frames until then

  // What is left of a frame's time in the GameCube's cycles, which Boto counts time in.
  double m_cycle_rest = 0;
  bool m_stopped = false;
  std::string m_error;
};
}  // namespace N64
