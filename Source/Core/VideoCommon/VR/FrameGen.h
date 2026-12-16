// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// SPDX-License-Identifier: GPL-3.0-or-later

// Frame Generation: Lossless Scaling's frame generation (LSFG), from Azahar VR
// (frame_xr/vis/frame_gen_logic.h), for Stereoscopic 3D. The shaders are read at run time from the
// player's own Lossless.dll (LSFG/lsfg_dll.c); nothing of it is ever bundled.
//
// The video thread makes the in-between frames when a picture of the game comes
// (VideoBackends/Vulkan/VKFrameGen.*): with picture N it makes those between N-1 and N, each eye's
// into a swapchain of its own, and publishes them with N. The XR pacing thread only picks which
// swapchain the screen's quads show at each refresh (SlotPicker): the in-between frames first, then
// N. So the picture is about one game frame later than without it.

#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace VR::FrameGen
{
// GFX_VR_FRAME_GEN: 0 Off, 1 2x, 2 3x, 3 60 FPS, 4 90 FPS, 5 120 FPS.
inline constexpr int MAX_MODE = 5;
inline constexpr int MAX_GENERATIONS = 3;  // up to 4x (30 to 120 FPS)

constexpr bool Enabled(int mode)
{
  return mode >= 1 && mode <= MAX_MODE;
}

// 2 or 3 for 2x and 3x; 1 otherwise.
constexpr int FixedMultiplier(int mode)
{
  return mode == 1 ? 2 : mode == 2 ? 3 : 1;
}

// 60, 90 or 120 for the targets; 0 otherwise.
constexpr int TargetFps(int mode)
{
  return mode == 3 ? 60 : mode == 4 ? 90 : mode == 5 ? 120 : 0;
}

// The most in-between frames a mode makes for one game frame.
constexpr int MostGenerations(int mode)
{
  return !Enabled(mode) ? 0 : TargetFps(mode) > 0 ? MAX_GENERATIONS : FixedMultiplier(mode) - 1;
}

// GFX_VR_FRAME_GEN_FLOW (25-100 %) as LSFG's optical-flow scale.
constexpr float FlowScale(int percent)
{
  return static_cast<float>(std::clamp(percent, 25, 100)) / 100.0f;
}

// How many in-between frames each game frame gets (Azahar VR's FrameGenPacer::OnGameFrame). The
// output is never more than the headset's refresh rate: 60 FPS at 2x on 90 Hz makes 90, not 120.
struct Pacer
{
  static constexpr int64_t MIN_INTERVAL_NS = 10'000'000;   // 100 FPS
  static constexpr int64_t MAX_INTERVAL_NS = 100'000'000;  // 10 FPS
  static constexpr int64_t DEFAULT_INTERVAL_NS = 33'333'333;

  int64_t arrival_ns = 0;
  int64_t interval_ns = DEFAULT_INTERVAL_NS;
  float credit = 0.0f;
  int count = 0;
  int last_mode = 0;

  void Reset() { *this = {}; }

  // A game frame came at `now_ns`: how many in-between frames to make before it.
  int OnGameFrame(int64_t now_ns, int mode, float display_hz)
  {
    if (mode != last_mode)
    {
      credit = 0.0f;
      last_mode = mode;
    }
    if (arrival_ns > 0 && now_ns > arrival_ns)
    {
      const int64_t dt = now_ns - arrival_ns;
      if (dt >= MIN_INTERVAL_NS && dt <= MAX_INTERVAL_NS)
        interval_ns = (interval_ns * 3 + dt) / 4;
    }
    arrival_ns = now_ns;
    if (!Enabled(mode))
    {
      credit = 0.0f;
      return count = 0;
    }
    const float dt_s = static_cast<float>(interval_ns) * 1.0e-9f;
    const float source_fps = dt_s > 0.0f ? 1.0f / dt_s : 30.0f;
    const int target = TargetFps(mode);
    float outputs;
    if (target <= 0)
    {
      const float mult = static_cast<float>(FixedMultiplier(mode));
      if (display_hz < 40.0f)
      {
        credit = 0.0f;
        return count = std::clamp(FixedMultiplier(mode) - 1, 0, MAX_GENERATIONS);
      }
      outputs = dt_s * std::min(source_fps * mult, display_hz);
    }
    else
    {
      const float fps =
          display_hz >= 40.0f ? std::min(static_cast<float>(target), display_hz) : target;
      outputs = dt_s * fps;
    }
    // 30 to 120 makes 3, 60 to 120 makes 1, 60 to 90 alternates 1 and 0, 60 to 60 makes none.
    if (outputs <= 1.02f)
    {
      credit = 0.0f;
      return count = 0;
    }
    credit += outputs;
    const int whole = std::max(1, static_cast<int>(std::floor(credit + 1.0e-4f)));
    count = std::min(whole - 1, MAX_GENERATIONS);
    credit -= static_cast<float>(count + 1);
    if (credit < 0.0f)
      credit = 0.0f;
    else if (count == MAX_GENERATIONS && credit >= 1.0f)
      credit = std::fmod(credit, 1.0f);
    return count;
  }
};

// The XR pacing thread's: at each refresh, which of a frame's pictures to show. 0 .. count-1 are its
// in-between frames, `count` the game's own (Azahar VR's FrameGenPacer::PickSlot).
struct SlotPicker
{
  int64_t start_ns = 0;
  int64_t interval_ns = 0;
  int count = 0;
  int last = 0;

  // A new frame is shown from `now_ns` on.
  void Start(int64_t now_ns, int count_, int64_t interval_ns_)
  {
    start_ns = now_ns;
    count = std::clamp(count_, 0, MAX_GENERATIONS);
    interval_ns = interval_ns_;
    last = 0;
  }

  int Pick(int64_t now_ns)
  {
    if (count <= 0 || interval_ns <= 0)
      return count;
    const int64_t elapsed = std::max<int64_t>(0, now_ns - start_ns);
    // Paused or stuck: the game's own picture.
    if (elapsed >= interval_ns * 3)
      return last = count;
    // Rounded, so a refresh that lands on a boundary shows the later picture.
    const int raw = static_cast<int>((elapsed * (count + 1) + interval_ns / 2) / interval_ns);
    return last = std::clamp(raw, last, count);
  }
};

// Where the player's own Lossless.dll may be, in order: `env` (BOTOVR_LSFG_DLL), the one Import
// Lossless.dll copied into the user folder, then Steam's libraries (`steam_libraries`, from
// SteamLibraries) and the usual Steam folders under `home`.
std::vector<std::string> CandidatePaths(const std::string& user_dir, const std::string& home,
                                        const std::string& env,
                                        const std::vector<std::string>& steam_libraries);

// The library folders ("path" entries) of Steam's libraryfolders.vdf.
std::vector<std::string> ParseLibraryFolders(std::string_view vdf);

// The Steam libraries on this machine (libraryfolders.vdf in the usual Steam folders under `home`).
std::vector<std::string> SteamLibraries(const std::string& home);

// Where Import Lossless.dll puts the file.
std::string ImportedPath(const std::string& user_dir);

enum class Import
{
  NotFound,     // no Lossless.dll in the Steam libraries
  NotLossless,  // not a DLL with the LSFG shaders
  NotCopied,    // the copy into the user folder failed
  Imported,
};

// Checks that `from` (empty: the first one found in the Steam libraries) is Lossless Scaling's
// Lossless.dll, and copies it into the user folder. File work: not on the XR pacing thread.
Import ImportDll(const std::string& from);
// The message for it (drafts).
const char* ImportMessage(Import result);

// The Lossless.dll to use, or "" (searches the candidates; the first one with the LSFG shaders).
std::string FindDll();

// What Frame Generation is doing, for the stats. The Vulkan side sets it each game frame; any
// thread reads it (an atomic, no lock).
enum class State : int
{
  Off,          // not chosen, or not in Stereoscopic 3D
  Running,      // makes in-between frames
  NextGame,     // Lossless.dll came during a game: the GPU's features for it come with the next start
  NoDll,        // no Lossless.dll found
  Unsupported,  // this GPU or this headset's pictures cannot have it
  Error,        // Lossless.dll could not be read, or the shaders could not be made
};
void SetState(State state);
State GetState();

// The stats' Frame Gen row (as Azahar VR's): the choice as the menu names it, or what stops it.
std::string StateText(int mode, State state);
// The Frame Gen FPS row: "120 (+60)", all the frames a second and the in-between ones among them;
// "60 (bypass)" while it adds none; "-" while it does not run.
std::string FpsText(int mode, State state, int total_fps, int generated_fps);
}  // namespace VR::FrameGen
