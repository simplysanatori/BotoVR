// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// SPDX-License-Identifier: GPL-3.0-or-later

// Optimize, from Azahar VR (frame_xr/optimize_probe.*). The Graphics section's Optimize row closes the
// menu and watches kSeconds seconds of play (the seconds Dynamic Resolution gets, VRPerf.h), with the
// GPU timer on for them. Then it sets Internal Resolution and turns Dynamic Resolution on:
//   - the scale: the highest whose game frame's GPU time fits kLoadShare of the refresh, and whose
//     second's GPU time fits kBusyShare of it. A frame's time at another scale is GpuAt's guess: kFixedShare
//     of it does not grow with the pixels. It never goes more than one step over the scale it measured,
//     nor up while pairs are left out because the GPU was still busy;
//   - not measured (no GPU time): one step down when pairs were left out, else the scale as it is;
//   - Internal Resolution is set so that Dynamic Resolution's top (the setting and MAX_UP steps) is that
//     scale. Dynamic Resolution starts the game there and steps down when a scene needs it. Where no
//     setting has that top (under 3x), the scale is remembered as the game's level instead.
// Nothing else changes.

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace VR::Perf
{
struct Second;
}

namespace VR::Optimize
{
inline constexpr int SECONDS = 10;        // judged seconds it measures
inline constexpr int SETTLE_SECONDS = 2;  // left out after the press, a pause or a new scale
inline constexpr int GIVE_UP_SECONDS = 40;
inline constexpr double LOAD_SHARE = 0.8;
inline constexpr double BUSY_SHARE = 0.85;
inline constexpr double FIXED_SHARE = 0.3;
inline constexpr double UP_REPEAT_SHARE = 0.02;
inline constexpr double DOWN_REPEAT_SHARE = 0.05;
inline constexpr int MAX_SCALE = 8;
// Dynamic Resolution's steps over the setting (DynamicResolutionController.h, Controller::MAX_UP).
inline constexpr int STEPS = 2;

// One second of play.
struct Sample
{
  double seconds = 1.0;
  double period_ms = 0.0;
  uint32_t game_frames = 0;
  double gpu_ms = 0.0;  // a frame's GPU time (0: not measured)
  uint32_t pairs = 0;   // eye pairs, timed or left out
  uint32_t left_out = 0;
  int scale = 0;  // the scale drawn (0: not known)
  bool live = true;
};

constexpr bool Judged(const Sample& s)
{
  return s.live && s.game_frames > 0 && s.period_ms > 0.0 && s.scale > 0 && s.seconds > 0.0;
}

// A frame's GPU time `gpu_ms` at scale `from`, guessed at scale `to`.
constexpr double GpuAt(double gpu_ms, int from, int to)
{
  if (from <= 0 || to <= 0)
    return gpu_ms;
  const double r = static_cast<double>(to) / static_cast<double>(from);
  return gpu_ms * (FIXED_SHARE + (1.0 - FIXED_SHARE) * r * r);
}

// Dynamic Resolution's top for Internal Resolution `setting`.
constexpr int CeilingOf(int setting, int steps, int max = MAX_SCALE)
{
  if (steps <= 0)
    return setting;
  const int capped = setting > max ? setting : max;
  return setting + steps < capped ? setting + steps : capped;
}

// The lowest Internal Resolution whose top is `scale` (the most room for Dynamic Resolution under it);
// else the highest under it, at least 1.
constexpr int SettingFor(int scale, int steps, int max = MAX_SCALE)
{
  for (int s = 1; s <= max; ++s)
  {
    if (CeilingOf(s, steps, max) == scale)
      return s;
  }
  int best = 1;
  for (int s = 1; s <= max; ++s)
  {
    if (CeilingOf(s, steps, max) <= scale)
      best = s;
  }
  return best;
}

struct Plan
{
  int scale = 0;       // the scale to draw at (Dynamic Resolution's top)
  int setting = 0;     // Internal Resolution
  bool seed = false;   // the setting's top is not `scale`: it is remembered as the game's level
  bool measured = false;
  int from = 0;  // the scale it measured at
  double gpu_ms = 0.0;
  double period_ms = 0.0;
  double load_ms = 0.0;  // at `scale`
  double fps = 0.0;
  double repeat_share = 0.0;
};

// `seconds`: the judged ones, oldest first; `most`: the highest scale worth drawing.
Plan Decide(const std::vector<Sample>& seconds, int steps = STEPS, int most = MAX_SCALE);

// The seconds it takes.
class Probe
{
public:
  enum class Step
  {
    Idle,
    Measuring,
    Done,
    Stopped
  };
  void Start(const std::string& game);
  void Cancel();
  Step Note(const Sample& s, const std::string& game);
  bool Running() const { return m_running; }
  int Percent() const { return static_cast<int>(m_samples.size()) * 100 / SECONDS; }
  const std::vector<Sample>& Seconds() const { return m_samples; }

private:
  bool m_running = false;
  std::string m_game;
  int m_settle = 0;
  int m_total = 0;
  int m_last_scale = 0;
  std::vector<Sample> m_samples;
};

// The messages (drafts).
std::string ResultMessage(const Plan& plan);
std::string ProgressMessage(int percent);
inline constexpr const char* STOPPED_MESSAGE = "Optimize: Stopped";
inline constexpr const char* NO_GAME_MESSAGE = "Optimize needs a running game.";

#ifdef ENABLE_VR
// The running app.
// Any thread (the menu's row, the settings page's button): starts at the next second, while a game runs
// in VR. False when none does.
bool Ask();
// Any thread: a run is asked for or under way (the GPU timer runs for it).
bool Running();
// Host thread, each second (VRPerf.cpp).
void OnSecond(const Perf::Second& second);
// XR pacing thread (VrUi): the result to apply, once.
std::optional<Plan> TakePlan();
#endif
}  // namespace VR::Optimize
