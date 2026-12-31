// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// SPDX-License-Identifier: GPL-3.0-or-later

#include "VideoCommon/VR/Perf/Optimize.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <utility>

#include <fmt/format.h>

#ifdef ENABLE_VR
#include "Common/Logging/Log.h"
#include "Common/CommonTypes.h"
#include "Common/HookableEvent.h"
#include "Common/Timer.h"
#include "Core/ConfigManager.h"
#include "Core/Core.h"
#include "VideoCommon/VR/OpenXRManager.h"
#include "VideoCommon/VR/Perf/DynamicResolution.h"
#include "VideoCommon/VR/FrameUI/VrUi.h"
#include "VideoCommon/VR/Perf/VRPerf.h"
#include "VideoCommon/VideoConfig.h"
#endif

namespace VR::Optimize
{
namespace
{
double Median(std::vector<double> v)
{
  if (v.empty())
    return 0.0;
  std::ranges::sort(v);
  const std::size_t n = v.size();
  return n % 2 ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
}
}  // namespace

Plan Decide(const std::vector<Sample>& seconds, int steps, int most)
{
  Plan p;
  std::vector<const Sample*> judged;
  for (const Sample& s : seconds)
  {
    if (Judged(s))
      judged.push_back(&s);
  }
  if (judged.empty())
  {
    p.scale = p.from = 1;
    p.setting = SettingFor(1, steps);
    p.seed = CeilingOf(p.setting, steps) != p.scale;
    return p;
  }
  p.from = judged.back()->scale;
  std::vector<double> gpu, period, fps, repeats;
  for (const Sample* s : judged)
  {
    if (s->gpu_ms > 0.0)
      gpu.push_back(GpuAt(s->gpu_ms, s->scale, p.from));  // all at the last scale
    period.push_back(s->period_ms);
    fps.push_back(s->game_frames / s->seconds);
    if (s->pairs >= 30)
      repeats.push_back(static_cast<double>(s->left_out) / s->pairs);
  }
  p.measured = gpu.size() * 2 >= judged.size() && gpu.size() >= 3;
  p.gpu_ms = Median(gpu);
  p.period_ms = Median(period);
  p.fps = Median(fps);
  p.repeat_share = Median(repeats);
  const bool troubled = p.repeat_share > DOWN_REPEAT_SHARE;
  const bool calm = p.repeat_share <= UP_REPEAT_SHARE;
  const int top_most = std::max(1, std::min(most, MAX_SCALE));
  if (p.measured)
  {
    const int top = std::clamp(calm ? p.from + 1 : p.from, 1, top_most);
    const double budget = LOAD_SHARE * p.period_ms;
    p.scale = 1;
    for (int f = top; f >= 1; --f)
    {
      const double load = GpuAt(p.gpu_ms, p.from, f);
      const double busy = p.fps * load;  // ms a second
      if (load <= budget && busy <= BUSY_SHARE * 1000.0)
      {
        p.scale = f;
        break;
      }
    }
    p.load_ms = GpuAt(p.gpu_ms, p.from, p.scale);
  }
  else
  {
    p.scale = std::clamp(troubled ? p.from - 1 : p.from, 1, top_most);
  }
  p.setting = SettingFor(p.scale, steps);
  p.seed = CeilingOf(p.setting, steps) != p.scale;
  return p;
}

void Probe::Start(const std::string& game)
{
  m_running = true;
  m_game = game;
  m_settle = SETTLE_SECONDS;
  m_total = 0;
  m_last_scale = 0;
  m_samples.clear();
}

void Probe::Cancel()
{
  m_running = false;
  m_samples.clear();
}

Probe::Step Probe::Note(const Sample& s, const std::string& game)
{
  if (!m_running)
    return Step::Idle;
  if (game != m_game || ++m_total > GIVE_UP_SECONDS)
  {
    m_running = false;
    return Step::Stopped;
  }
  if (!Judged(s))
  {
    m_settle = SETTLE_SECONDS;  // paused, the menu, a load
    return Step::Measuring;
  }
  if (m_last_scale != 0 && m_last_scale != s.scale)
    m_settle = std::max(m_settle, SETTLE_SECONDS);  // the new scale's own hitch
  m_last_scale = s.scale;
  if (m_settle > 0)
  {
    --m_settle;
    return Step::Measuring;
  }
  m_samples.push_back(s);
  if (static_cast<int>(m_samples.size()) >= SECONDS)
  {
    m_running = false;
    return Step::Done;
  }
  return Step::Measuring;
}

std::string ResultMessage(const Plan& plan)
{
  return fmt::format("Optimize: Internal Resolution {}x, Dynamic Resolution On", plan.setting);
}

std::string ProgressMessage(int percent)
{
  return fmt::format("Optimize: Measuring {}%", std::clamp(percent, 0, 100));
}

#ifdef ENABLE_VR
namespace
{
// A press that no second answers is dropped after this (VR ended at once).
constexpr u64 ASK_TIMEOUT_US = 5'000'000;

std::mutex s_mutex;
Probe s_probe;
std::atomic<bool> s_asked{false};
std::atomic<u64> s_asked_us{0};
std::atomic<bool> s_running{false};
std::optional<Plan> s_plan;
Common::EventHook s_state_hook;

void Cancel()
{
  std::lock_guard lock(s_mutex);
  s_asked.store(false);
  s_running.store(false);
  s_probe.Cancel();
}

Sample ToSample(const Perf::Second& second, bool immersive)
{
  Sample s;
  s.seconds = second.seconds;
  s.period_ms = second.period_ms;
  s.game_frames = static_cast<uint32_t>(std::lround(std::max(0.0, second.fps * second.seconds)));
  s.gpu_ms = second.gpu_frames > 0 ? second.gpu_ms : 0.0;
  s.pairs = second.gpu_frames + second.skipped_pairs;
  // In Immersive a pair left out was shown, only not timed (VRPerf.h).
  s.left_out = Perf::UntimedShown(immersive) ? 0 : second.skipped_pairs;
  s.scale = second.efb_scale;
  s.live = second.running;
  return s;
}
}  // namespace

bool Ask()
{
  if (SConfig::GetInstance().GetGameID().empty() || !g_openxr || !g_openxr->IsSessionRunning())
    return false;
  // A game that stops ends it. Not under s_mutex: the callback takes it.
  static std::once_flag s_hook_once;
  std::call_once(s_hook_once, [] {
    s_state_hook = Core::AddOnStateChangedCallback([](Core::State state) {
      if (state == Core::State::Uninitialized)
        Cancel();
    });
  });
  s_asked_us.store(Common::Timer::NowUs());
  s_asked.store(true);
  s_running.store(true);  // the GPU timer from now: the first judged second is measured too
  return true;
}

bool Running()
{
  return s_running.load(std::memory_order_relaxed);
}

void OnSecond(const Perf::Second& second)
{
  std::lock_guard lock(s_mutex);
  const std::string& game = SConfig::GetInstance().GetGameID();
  const bool immersive = g_ActiveConfig.stereo_mode == StereoMode::OpenXR;
  const Sample sample = ToSample(second, immersive);
  if (s_asked.exchange(false))
  {
    s_plan.reset();
    if (game.empty() || Common::Timer::NowUs() - s_asked_us.load() > ASK_TIMEOUT_US)
    {
      s_running.store(false);
      if (game.empty())
        UI::VrUi::PostToast(NO_GAME_MESSAGE, 3000);
      return;
    }
    s_probe.Start(game);
    INFO_LOG_FMT(VIDEO, "Optimize: measuring {} seconds of play at {}x", SECONDS, sample.scale);
    UI::VrUi::PostBriefToast(ProgressMessage(0));
    return;  // this second was the menu's
  }
  switch (s_probe.Note(sample, game))
  {
  case Probe::Step::Idle:
    return;
  case Probe::Step::Measuring:
    UI::VrUi::PostBriefToast(ProgressMessage(s_probe.Percent()));
    return;
  case Probe::Step::Stopped:
    s_running.store(false);
    INFO_LOG_FMT(VIDEO, "Optimize: stopped ({} judged seconds; the game changed or too little play)",
                 s_probe.Seconds().size());
    UI::VrUi::PostToast(STOPPED_MESSAGE, 4000);
    return;
  case Probe::Step::Done:
    break;
  }
  s_running.store(false);
  // Immersive: no higher than the scale that covers the eye image.
  const int eye = immersive ? DynamicResolution::GetEyeCeiling() : 0;
  const Plan p = Decide(s_probe.Seconds(), STEPS, eye > 0 ? eye : MAX_SCALE);
  INFO_LOG_FMT(VIDEO,
               "Optimize: at {}x a frame's GPU time {:.2f} ms{}, {:.1f} game frames a second, refresh "
               "{:.2f} ms, pairs left out {:.1f} %: {}x ({:.2f} ms of {:.2f}), Internal Resolution "
               "{}x{}",
               p.from, p.gpu_ms, p.measured ? "" : " (not measured)", p.fps, p.period_ms,
               100.0 * p.repeat_share, p.scale, p.load_ms, LOAD_SHARE * p.period_ms, p.setting,
               p.seed ? " (the scale as the game's level)" : "");
  s_plan = p;
}

std::optional<Plan> TakePlan()
{
  std::lock_guard lock(s_mutex);
  return std::exchange(s_plan, std::nullopt);
}
#endif
}  // namespace VR::Optimize
