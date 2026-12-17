// Copyright 2026 Boto VR contributors
// SPDX-License-Identifier: GPL-2.0-or-later

// The sounds of an unlocked achievement: which there are, and where their files are.

#pragma once

#include <array>
#include <atomic>
#include <functional>
#include <mutex>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include "Common/CommonTypes.h"

namespace VR::UI
{
// Config::RA_UNLOCK_SOUND_GAMECUBE and _WII.
enum class UnlockSound : int
{
  Off,
  LevelUp,
  Chime,
  Custom,  // the player's own file
  Dolphin,
  DuckStation,
  PPSSPP,
  RetroArch,
  PS3,
  PS5,
  PS5Platinum,
  Xbox360,
  XboxOne,
  XboxOneRare,
  SteamDeck,
};
constexpr int NUM_UNLOCK_SOUNDS = 15;

enum class UnlockSoundGroup
{
  General,
  Emulators,
  Consoles,
};

struct UnlockSoundInfo
{
  const char* name;
  UnlockSoundGroup group;
  const char* file;  // null: Off and Chime have none
  // The console makers' sounds are not in the app: downloaded when they are first chosen.
  const char* url = nullptr;
  const char* sha1 = nullptr;
};

// In the order of the enum.
std::span<const UnlockSoundInfo> GetUnlockSounds();
// What is not one of them is Level Up.
UnlockSound ToUnlockSound(int value);
// There or not; empty for Off and Chime.
std::string GetUnlockSoundPath(UnlockSound sound);

// GameCube, Wii. Any thread.
std::array<int, 2> GetChosenUnlockSounds();
// Host thread.
void SetUnlockSound(bool wii, int sound);

// Downloads them, one after the other, on a thread of its own.
class UnlockSoundDownloads
{
public:
  ~UnlockSoundDownloads();

  // Any thread. Nothing for a sound that is there, on its way or not for download.
  void Want(UnlockSound sound);
  // The last one that came, once; -1: none.
  int TakeArrived() { return m_arrived.exchange(-1); }

private:
  void Run();

  std::mutex m_mutex;
  std::vector<UnlockSound> m_wanted;  // the first is on its way
  std::thread m_thread;
  bool m_running = false;
  std::atomic<bool> m_quit = false;
  std::atomic<int> m_arrived = -1;
};
}  // namespace VR::UI
