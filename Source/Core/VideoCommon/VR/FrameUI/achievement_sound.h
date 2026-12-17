// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// SPDX-License-Identifier: GPL-3.0-or-later

// The achievement unlock sound: one per unlock, played through cubeb on a thread of its own, so
// the caller never blocks and no file is read on the drawing thread. Independent of Menu Sounds
// (ui_sound.h). Takes no emulator types: the caller gives the file's path (or none, for the
// built-in chime). Its own enabled flag and volume.

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace FrameXr::Achievements::Sound {

/// A sound, ready to play: interleaved stereo signed 16-bit samples at `rate`.
struct Clip {
    int rate = 0;
    std::vector<int16_t> samples;
};

/// The built-in unlock chime when no file is given: a bright two-note rise, about 0.45 s, quiet
/// enough at full volume (pure, unit tested).
Clip SynthesizeUnlock(int rate = 48000);

/// A RIFF/WAVE file of 16-bit PCM (mono or stereo) as a Clip: cut to `max_ms` with a linear
/// fade over its last `fade_ms`, every sample times `gain`. Nothing for any other file (pure).
std::optional<Clip> DecodeWav(const std::vector<uint8_t>& bytes, float gain, int max_ms,
                              int fade_ms);

/// The files are of all loudnesses, and some start with a second of nothing: without its leading
/// silence, at most `max_ms` long with a fade, and as loud as the others (pure, unit tested).
Clip Tidy(Clip clip, int max_ms, int fade_ms);

/// On or off (default on). Any thread.
void SetEnabled(bool on);
bool IsEnabled();
/// 0..1 (default 0.5, about -6 dB). Clamped. Any thread.
void SetVolume(float volume);
float Volume();

/// Loads the sound (the WAV at `wav_path`, or the built-in chime when empty) and opens the audio
/// device ahead of the first unlock. Any thread; returns at once.
void Prepare(const std::string& wav_path);
/// Plays one unlock sound, starting at once and overlapping any still playing. Any thread; never
/// blocks. Nothing when disabled.
void PlayUnlock();
/// Stops the thread and closes the device.
void Shutdown();

} // namespace FrameXr::Achievements::Sound
