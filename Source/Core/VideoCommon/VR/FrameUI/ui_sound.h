// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// SPDX-License-Identifier: GPL-3.0-or-later

// The VR menu's sounds: a soft tick when the beam comes onto a control, a click when one is
// pressed, rising and falling tones for a switch and a tab, and one for going back. The click is
// Steam's own UI sound (steamui/sounds/deck_ui_navigation.wav, about 40 ms), read at run time from
// the Steam install on the machine; nothing of Valve's is bundled. Without it the click is made
// here like the others. Played quietly through cubeb on a thread of its own: the XR pacing thread
// only signals it (no file reading, decoding or audio calls there).

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace FrameXr::UiSound
{
enum class Cue : uint8_t
{
  Click = 0,
  Hover = 1,
  ToggleOn = 2,
  ToggleOff = 3,
  Tab = 4,
  Back = 5,
  Count = 6,
};

// Menu Sounds (GFX_VR_MENU_SOUNDS). Any thread.
void SetEnabled(bool on);
bool IsEnabled();
// Loads the sounds and opens the audio device ahead of the first Play. Any thread; returns at once.
void Prepare();
// Plays a cue when Menu Sounds is on, cutting any cue still playing. Any thread; never blocks.
void Play(Cue cue);
// Stops the thread and closes the device.
void Shutdown();

// A sound, ready to play: interleaved stereo signed 16-bit samples at `rate`.
struct Clip
{
  int rate = 0;
  std::vector<int16_t> samples;
};

// A soft, short stereo cue at `rate` Hz (pure, unit tested).
Clip SynthesizeCue(Cue cue, int rate = 48000);

// A RIFF/WAVE file of 16-bit PCM (mono or stereo) as a Clip: cut to `max_ms` with a linear fade
// over its last `fade_ms`, every sample times `gain`. Nothing for any other file.
std::optional<Clip> DecodeWav(const std::vector<uint8_t>& bytes, float gain, int max_ms,
                              int fade_ms);

// Where the click may be, in order: Steam's data folder under XDG_DATA_HOME (or ~/.local/share),
// then ~/.steam/steam.
std::vector<std::string> ClickPaths(const std::string& home, const std::string& xdg_data_home);
}  // namespace FrameXr::UiSound
