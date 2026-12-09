// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <charconv>
#include <optional>
#include <string_view>

// The CPU's and GPU's temperatures from Linux's thermal zones, and what limits the game, for the
// stats. From Azahar VR (vis/thermal_stats.h). No files here (unit tested).
namespace VR::Perf
{
enum class ThermalZone
{
  Other,
  Cpu,
  Gpu,
};

// A zone's `type`: the Frame's (cpu-0-0, gpuss-0) and a PC's (x86_pkg_temp, k10temp, amdgpu).
inline ThermalZone ClassifyThermalZone(std::string_view type)
{
  if (type.starts_with("cpu") || type == "x86_pkg_temp" || type == "k10temp" ||
      type == "coretemp")
  {
    return ThermalZone::Cpu;
  }
  if (type.starts_with("gpu") || type == "amdgpu")
    return ThermalZone::Gpu;
  return ThermalZone::Other;
}

// A zone's `temp`, in thousandths of a degree ("54300\n" is 54.3 °C). None outside 5 to 130 °C:
// a sensor that is stuck or not there.
inline std::optional<float> ParseThermalMilliC(std::string_view text)
{
  while (!text.empty() && (text.front() == ' ' || text.front() == '\t'))
    text.remove_prefix(1);
  while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' '))
    text.remove_suffix(1);
  long value = 0;
  const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
  if (error != std::errc{} || end != text.data() + text.size() || value < 5'000 ||
      value > 130'000)
  {
    return std::nullopt;
  }
  return static_cast<float>(value) / 1000.0f;
}

struct LimitInput
{
  std::optional<float> cpu;  // percent
  std::optional<float> gpu;
  std::optional<float> cpu_temp;  // °C
  std::optional<float> gpu_temp;
  double speed = 0.0;  // 1 is full speed
  double fps = 0.0;
  int slow_frames = 0;
  int late_frames = 0;
};

// What holds the game back: GPU, CPU, Thermal, one of them + Thermal, FPS Cap or None. Azahar VR's
// ClassifyLimitingFactor.
inline const char* GetLimit(const LimitInput& in)
{
  const auto hot = [](const std::optional<float>& c) { return c && *c >= 85.0f; };
  const float cpu = in.cpu.value_or(-1.0f);
  const float gpu = in.gpu.value_or(-1.0f);
  const bool thermal = hot(in.cpu_temp) || hot(in.gpu_temp);
  const bool gpu_high = gpu >= 85.0f;
  const bool cpu_high = cpu >= 85.0f;
  const bool slow = in.speed > 0.05 && in.speed < 0.94;
  const bool gpu_bound = gpu_high && (!cpu_high || gpu >= cpu);
  const bool cpu_bound = (cpu_high && !gpu_bound) || (slow && !gpu_high);
  if (gpu_bound && thermal)
    return "GPU + Thermal";
  if (cpu_bound && thermal)
    return "CPU + Thermal";
  if (thermal)
    return "Thermal";
  if (gpu_bound)
    return "GPU";
  if (cpu_bound)
    return "CPU";
  if (in.fps > 1.0 && in.speed >= 0.96 && in.slow_frames == 0 && in.late_frames == 0)
    return "FPS Cap";
  return "None";
}
}  // namespace VR::Perf
