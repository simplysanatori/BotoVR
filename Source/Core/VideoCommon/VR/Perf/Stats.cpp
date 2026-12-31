// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include "VideoCommon/VR/Perf/Stats.h"
#include "VideoCommon/VR/Perf/Thermal.h"

#ifdef ENABLE_VR

#include <atomic>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "Common/Config/Config.h"
#include "Common/HookableEvent.h"
#include "Common/Logging/Log.h"
#include "Common/Timer.h"
#include "Core/Config/GraphicsSettings.h"
#include "Core/Core.h"
#include "VideoCommon/VideoConfig.h"
#include "VideoCommon/VideoEvents.h"

#ifdef _WIN32
#include <Windows.h>
#endif

namespace VR::Perf
{
namespace
{
std::mutex s_frames_mutex;
FrameTimes s_frames;

std::mutex s_stats_mutex;
Stats s_stats;
std::atomic<u32> s_serial{0};

// The host thread's, but for reading s_measuring.
std::atomic<bool> s_measuring{false};
Common::EventHook s_frame_hook;
Common::EventHook s_state_hook;
CpuLoad s_cpu;

#ifdef __linux__
// The files with the GPU's clock (Hz; the Frame's, as Azahar for Frame reads it) and its load
// (percent; amdgpu), empty where there is none.
struct GpuFiles
{
  std::string clock;
  std::string load;
};

GpuFiles FindGpuFiles()
{
  namespace fs = std::filesystem;
  GpuFiles files;
  std::error_code error;
  for (const auto& entry : fs::directory_iterator("/sys/class/devfreq", error))
  {
    if (entry.path().filename().string().find("gpu") != std::string::npos)
      files.clock = (entry.path() / "cur_freq").string();
  }
  for (const auto& entry : fs::directory_iterator("/sys/class/drm", error))
  {
    const fs::path path = entry.path() / "device" / "gpu_busy_percent";
    if (files.load.empty() && fs::exists(path, error))
      files.load = path.string();
  }
  return files;
}

struct ThermalFile
{
  std::string temp;
  ThermalZone zone;
};

// The CPU's and GPU's zones, read once: none where there are none.
std::vector<ThermalFile> FindThermalFiles()
{
  namespace fs = std::filesystem;
  std::vector<ThermalFile> files;
  std::error_code error;
  for (const auto& entry : fs::directory_iterator("/sys/class/thermal", error))
  {
    if (!entry.path().filename().string().starts_with("thermal_zone"))
      continue;
    std::ifstream type_file(entry.path() / "type");
    std::string type;
    if (!std::getline(type_file, type))
      continue;
    const ThermalZone zone = ClassifyThermalZone(type);
    if (zone != ThermalZone::Other)
      files.push_back({(entry.path() / "temp").string(), zone});
  }
  return files;
}

void ReadTemperatures(Stats* stats)
{
  static const std::vector<ThermalFile> files = FindThermalFiles();
  for (const ThermalFile& file : files)
  {
    std::ifstream in(file.temp);
    std::string text;
    if (!std::getline(in, text))
      continue;
    const std::optional<float> c = ParseThermalMilliC(text);
    if (!c)
      continue;
    std::optional<float>& hottest = file.zone == ThermalZone::Cpu ? stats->cpu_temp : stats->gpu_temp;
    if (!hottest || *c > *hottest)
      hottest = c;
  }
}

template <typename T>
std::optional<T> ReadNumber(const std::string& path)
{
  if (path.empty())
    return std::nullopt;
  std::ifstream file(path);
  T number{};
  if (!(file >> number))
    return std::nullopt;
  return number;
}
#endif

void ReadLoads(Stats* stats)
{
#ifdef __linux__
  std::ifstream stat("/proc/stat");
  stats->cpu = s_cpu.Update(stat);
  static const GpuFiles files = FindGpuFiles();
  stats->gpu = ReadNumber<float>(files.load);
  if (const auto hz = ReadNumber<u64>(files.clock))
    stats->gpu_mhz = static_cast<int>(*hz / 1'000'000);
  ReadTemperatures(stats);
#elif defined(_WIN32)
  const auto count = [](const FILETIME& time) {
    return (static_cast<u64>(time.dwHighDateTime) << 32) | time.dwLowDateTime;
  };
  // The kernel's time has the idle time in it.
  FILETIME idle{}, kernel{}, user{};
  if (GetSystemTimes(&idle, &kernel, &user))
  {
    const u64 total = count(kernel) + count(user);
    stats->cpu = s_cpu.Update(total, total - count(idle));
  }
#endif
}

void BreakFrameTimes()
{
  std::lock_guard lock(s_frames_mutex);
  s_frames.Break();
}
}  // namespace

void SetMeasuring(bool on)
{
  if (s_measuring.exchange(on) == on)
    return;
  INFO_LOG_FMT(VIDEO, "Stats: measuring {}", on ? "on" : "off");
  if (!on)
  {
    s_frame_hook.reset();
    s_state_hook.reset();
    return;
  }

  {
    std::lock_guard lock(s_frames_mutex);
    s_frames = {};
  }
  s_cpu = {};
  s_frame_hook =
      GetVideoEvents().after_present_event.Register([](const PresentInfo& present_info) {
        if (present_info.reason == PresentInfo::PresentReason::VideoInterfaceDuplicate)
          return;
        const u64 now_us = Common::Timer::NowUs();
        std::lock_guard lock(s_frames_mutex);
        s_frames.Add(now_us);
      });
  s_state_hook = Core::AddOnStateChangedCallback([](Core::State) { BreakFrameTimes(); });
}

bool IsMeasuring()
{
  return s_measuring.load(std::memory_order_relaxed);
}

void Publish(const Second& second)
{
  Stats stats;
  stats.second = second;
  if (s_measuring)
  {
    {
      std::lock_guard lock(s_frames_mutex);
      stats.frames = s_frames.Take();
    }
    if (stats.frames->frames == 0)
      stats.frames.reset();
    ReadLoads(&stats);
  }
  stats.setting = Config::Get(Config::GFX_EFB_SCALE);
  stats.every_refresh = g_ActiveConfig.vr_eager_heartbeat;
  stats.resolution = DynamicResolution::GetStatus();
  stats.super_resolution = g_ActiveConfig.vr_super_resolution;
  stats.frame_gen = g_ActiveConfig.vr_frame_gen;
  stats.frame_gen_state = FrameGen::GetState();

  std::lock_guard lock(s_stats_mutex);
  stats.serial = s_serial.load(std::memory_order_relaxed) + 1;
  s_stats = std::move(stats);
  s_serial.store(s_stats.serial, std::memory_order_release);
}

Stats GetStats()
{
  std::lock_guard lock(s_stats_mutex);
  return s_stats;
}

u32 GetStatsSerial()
{
  return s_serial.load(std::memory_order_acquire);
}

void ResetStats()
{
  std::lock_guard lock(s_stats_mutex);
  s_stats = {};
  s_serial.store(0, std::memory_order_release);
}
}  // namespace VR::Perf

#endif  // ENABLE_VR
