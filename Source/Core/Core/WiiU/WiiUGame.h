// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>

#include <boto/boto_wiiu.h>

#include "Common/CommonTypes.h"
#include "Core/HW/WiiUPad.h"
#include "Core/PowerPC/CPUCoreBase.h"
#include "Core/WiiU/WiiULibrary.h"

namespace Core
{
class System;
}

namespace WiiU
{
// What a game gets from the rest of Boto.
struct Devices
{
  // CPU thread.
  std::function<void()> update_input;  // before the pads are read
  std::function<WiiUPadStatus(int)> read_pad;
  std::function<void(int, bool)> rumble;
  // The library's thread: one of the two screens, stereo, how many of each, at 48000 Hz.
  std::function<void(int, const s16*, size_t)> audio;
};
// The Wii U controllers as they are set up, and Boto's mixer.
Devices GetDevices(Core::System& system);

struct Folders
{
  std::string data, user, cache;
};
Folders GetFolders();

// A game in the library, in place of the PowerPC (as the FIFO player is). Opened, run and closed on
// the CPU thread, but it runs by itself, on the library's threads: Run()
// only looks after it.
class Game final : public CPUCoreBase
{
public:
  // Null: `error` is for the player.
  static std::unique_ptr<Game> Open(Core::System& system, const Library& library, Devices devices,
                                    const BotoWiiUVulkan* vulkan, const BotoWiiUVideo* video,
                                    const Folders& folders, const std::string& path,
                                    std::string* error);
  // The saves are on disk after it.
  ~Game() override;
  Game(const Game&) = delete;
  Game& operator=(const Game&) = delete;

  // Why the game stopped by itself, or empty.
  const std::string& GetError() const { return m_error; }

  bool Init() override { return true; }
  void Shutdown() override {}
  void ClearCache() override {}
  // As long as the CPU state is Running.
  void Run() override;
  // There are no steps.
  void SingleStep() override {}
  const char* GetName() const override { return "Wii U"; }

private:
  Game(Core::System& system, const Library& library, Devices devices);

  void ReadPads();
  void ApplyRumble();
  void ApplySpeed();
  void ApplyStereo();
  void OnStopped();

  static void OnLog(void* user, int level, const char* text);
  static void OnAudio(void* user, int screen, const int16_t* stereo, size_t frames);
  static int OnReadPad(void* user, int player, BotoWiiUPad* pad);
  static void OnRumble(void* user, int player, int on);

  Core::System& m_system;
  Library m_library;
  Devices m_devices;
  BotoWiiU* m_game = nullptr;

  // Between the CPU thread and the library's.
  struct Pad
  {
    bool connected = false;
    BotoWiiUPad state{};
    bool rumble = false;  // as the game wants it
  };
  std::mutex m_pads_lock;
  std::array<Pad, WiiUPads::COUNT> m_pads;
  std::array<bool, WiiUPads::COUNT> m_rumbles{};  // as the motors are

  int m_speed = 100;  // percent, as the library has it
  u64 m_stereo = 0;   // WiiUVideo::Stereo::serial of what the library has
  // Of the TV: the console makes 48000 a second, so they tell how fast it runs.
  std::atomic<s64> m_sound_frames = 0;

  bool m_stopped = false;
  std::string m_error;
};
}  // namespace WiiU
