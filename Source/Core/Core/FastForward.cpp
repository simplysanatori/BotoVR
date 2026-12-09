// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/FastForward.h"

#include <atomic>

#include "AudioCommon/AudioCommon.h"
#include "Common/Config/Config.h"
#include "Core/Config/MainSettings.h"

namespace FastForward
{
namespace
{
// What Set put on the run's layer for the sound, to take away again.
std::atomic<bool> s_muted{false};
std::atomic<bool> s_pitch{false};

void ClearAudio(Core::System& system)
{
  if (s_pitch.exchange(false) &&
      Config::GetActiveLayerForConfig(Config::MAIN_AUDIO_PRESERVE_PITCH) ==
          Config::LayerType::CurrentRun)
  {
    Config::DeleteKey(Config::LayerType::CurrentRun, Config::MAIN_AUDIO_PRESERVE_PITCH);
  }
  if (s_muted.exchange(false) &&
      Config::GetActiveLayerForConfig(Config::MAIN_AUDIO_MUTED) == Config::LayerType::CurrentRun)
  {
    Config::DeleteKey(Config::LayerType::CurrentRun, Config::MAIN_AUDIO_MUTED);
    AudioCommon::UpdateSoundStream(system);
  }
}
}  // namespace

void Set(Core::System& system, bool on)
{
  const float normal = Config::GetBase(Config::MAIN_EMULATION_SPEED);
  Config::SetCurrent(Config::MAIN_EMULATION_SPEED, on ? static_cast<float>(Config::Get(Config::MAIN_FAST_FORWARD_SPEED)) / 100.0f : normal);
  ClearAudio(system);
  if (!on)
    return;
  switch (static_cast<Audio>(Config::Get(Config::MAIN_FAST_FORWARD_AUDIO)))
  {
  case Audio::NormalPitch:
    if (!Config::Get(Config::MAIN_AUDIO_PRESERVE_PITCH))
    {
      Config::SetCurrent(Config::MAIN_AUDIO_PRESERVE_PITCH, true);
      s_pitch = true;
    }
    break;
  case Audio::Muted:
    if (!Config::Get(Config::MAIN_AUDIO_MUTED))
    {
      // First, so that the flat window's throttle mute does not take it away (HotkeyScheduler).
      s_muted = true;
      Config::SetCurrent(Config::MAIN_AUDIO_MUTED, true);
      AudioCommon::UpdateSoundStream(system);
    }
    break;
  case Audio::SpedUp:
    break;
  }
}

bool IsOn()
{
  return Config::Get(Config::MAIN_EMULATION_SPEED) !=
         Config::GetBase(Config::MAIN_EMULATION_SPEED);
}

bool MutesAudio()
{
  // The run's layer is new for each game: a flag left from the last one does not count.
  return s_muted.load() && IsOn();
}
}  // namespace FastForward
