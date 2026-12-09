// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#ifdef ENABLE_VR

#include <optional>

#include "VideoCommon/VR/FrameGen.h"
#include "VideoCommon/VR/Perf/DynamicResolution.h"
#include "VideoCommon/VR/Perf/StatsCounters.h"
#include "VideoCommon/VR/Perf/VRPerf.h"

// What the stats in the headset show (GFX_VR_SHOW_STATS): the performance log's numbers of a
// second, and what is measured only while they are on.
namespace VR::Perf
{
struct Stats
{
  // Counts the seconds published. 0: none yet.
  u32 serial = 0;
  Second second;
  // Only while the stats are on.
  std::optional<FrameTimes::Second> frames;
  std::optional<float> cpu;  // percent of all cores
  std::optional<float> gpu;  // percent
  std::optional<int> gpu_mhz;
  // °C, the hottest zone of each (Thermal.h), where Linux has them.
  std::optional<float> cpu_temp;
  std::optional<float> gpu_temp;
  // Internal Resolution: the setting (0 is Auto), not what is in use (second.efb_scale).
  int setting = 0;
  bool every_refresh = true;
  DynamicResolution::Status resolution;
  // Super Resolution in use (0 Off, 1 AMD CAS, 2 SGSR 1); Frame Generation's choice in use (0 Off)
  // and what it is doing.
  int super_resolution = 0;
  int frame_gen = 0;
  FrameGen::State frame_gen_state = FrameGen::State::Off;
};

// Host thread. What is measured only for the stats: off, nothing of it runs.
void SetMeasuring(bool on);
// Any thread.
bool IsMeasuring();
// Host thread: a second that the game ran for all of.
void Publish(const Second& second);
// Any thread. The last one published in this session.
Stats GetStats();
// Its serial, without a lock.
u32 GetStatsSerial();
// A new session.
void ResetStats();
}  // namespace VR::Perf

#endif  // ENABLE_VR
