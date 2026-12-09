// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// SPDX-License-Identifier: GPL-3.0-or-later

// Menu Sounds as Azahar VR plays them (frame_xr/ui_sound.cpp), through cubeb instead of SDL.

#include "VideoCommon/VR/FrameUI/ui_sound.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>

#include "Common/Logging/Log.h"
#include "Common/Thread.h"

#ifdef HAVE_CUBEB
#include <cubeb/cubeb.h>
#include "AudioCommon/CubebUtils.h"
#endif

namespace FrameXr::UiSound
{
namespace
{
constexpr float GAIN = 0.5f;  // -6 dB: the file peaks at -16 dBFS, so about -22 here
constexpr int MAX_MS = 150;   // its sound is over in about 40 ms; the rest is a quiet tail
constexpr int FADE_MS = 40;
constexpr int SYNTH_RATE = 48000;
constexpr auto IDLE = std::chrono::seconds(10);
constexpr std::size_t CUE_COUNT = static_cast<std::size_t>(Cue::Count);

std::atomic<bool> s_enabled{true};

uint32_t Le32(const uint8_t* p)
{
  return static_cast<uint32_t>(p[0]) | static_cast<uint32_t>(p[1]) << 8 |
         static_cast<uint32_t>(p[2]) << 16 | static_cast<uint32_t>(p[3]) << 24;
}

uint16_t Le16(const uint8_t* p)
{
  return static_cast<uint16_t>(p[0] | p[1] << 8);
}

// What the audio callback plays: the cue's samples and how far it is. Under `mutex`.
struct Playing
{
  const Clip* clip = nullptr;
  std::size_t at = 0;
};

struct Player
{
  std::mutex mutex;
  std::condition_variable cv;
  std::thread thread;
  bool started = false;
  bool quit = false;
  bool has_cue = false;
  Cue pending_cue = Cue::Click;
  bool prepare = false;

  std::mutex play_mutex;
  Playing playing;
};

// Never destroyed: a thread still running at exit must not meet a destroyed std::thread.
Player& P()
{
  static Player* p = new Player;
  return *p;
}

std::optional<Clip> LoadSteamClick()
{
  const char* home = std::getenv("HOME");
  const char* xdg = std::getenv("XDG_DATA_HOME");
  for (const std::string& path : ClickPaths(home ? home : "", xdg ? xdg : ""))
  {
    std::ifstream f(path, std::ios::binary);
    if (!f)
      continue;
    const std::vector<uint8_t> bytes{std::istreambuf_iterator<char>(f),
                                     std::istreambuf_iterator<char>()};
    auto clip = DecodeWav(bytes, GAIN, MAX_MS, FADE_MS);
    if (clip)
    {
      INFO_LOG_FMT(VIDEO, "VR menu sounds: Steam's click, {} ms at {} Hz",
                   clip->samples.size() / 2 * 1000 / static_cast<std::size_t>(clip->rate),
                   clip->rate);
      return clip;
    }
    WARN_LOG_FMT(VIDEO, "VR menu sounds: {} is no 16-bit PCM WAVE file", path);
  }
  return std::nullopt;
}

// Every cue at one rate: the click's, if it is Steam's.
std::array<Clip, CUE_COUNT> BuildCues(int* rate)
{
  std::array<Clip, CUE_COUNT> cues{};
  *rate = SYNTH_RATE;
  if (auto steam = LoadSteamClick(); steam && steam->rate >= 8000)
  {
    *rate = steam->rate;
    cues[static_cast<std::size_t>(Cue::Click)] = std::move(*steam);
  }
  else
  {
    cues[static_cast<std::size_t>(Cue::Click)] = SynthesizeCue(Cue::Click, *rate);
  }
  for (std::size_t i = 1; i < CUE_COUNT; ++i)
    cues[i] = SynthesizeCue(static_cast<Cue>(i), *rate);
  return cues;
}

#ifdef HAVE_CUBEB
long DataCallback(cubeb_stream*, void* user, const void*, void* out, long frames)
{
  Player& p = *static_cast<Player*>(user);
  auto* samples = static_cast<int16_t*>(out);
  const std::size_t wanted = static_cast<std::size_t>(frames) * 2;
  std::size_t copied = 0;
  {
    std::lock_guard lock(p.play_mutex);
    if (p.playing.clip)
    {
      const std::vector<int16_t>& clip = p.playing.clip->samples;
      copied = std::min(wanted, clip.size() - std::min(clip.size(), p.playing.at));
      std::copy_n(clip.begin() + static_cast<std::ptrdiff_t>(p.playing.at), copied, samples);
      p.playing.at += copied;
      if (p.playing.at >= clip.size())
        p.playing.clip = nullptr;
    }
  }
  std::fill(samples + copied, samples + wanted, int16_t{0});
  return frames;
}

void StateCallback(cubeb_stream*, void*, cubeb_state)
{
}

// The device, open while cues are played and for IDLE after.
class Device
{
public:
  ~Device() { Close(); }

  bool Open(Player* player, int rate)
  {
    if (m_stream)
      return true;
    bool ok = false;
    m_worker.Execute([&] {
      m_context = CubebUtils::GetContext();
      if (!m_context)
        return;
      cubeb_stream_params params{};
      params.rate = static_cast<uint32_t>(rate);
      params.channels = 2;
      params.format = CUBEB_SAMPLE_S16NE;
      params.layout = CUBEB_LAYOUT_STEREO;
      uint32_t latency = 0;
      if (cubeb_get_min_latency(m_context.get(), &params, &latency) != CUBEB_OK)
        latency = 512;
      if (cubeb_stream_init(m_context.get(), &m_stream, "Boto VR Menu Sounds", nullptr, nullptr,
                            nullptr, &params, std::max<uint32_t>(latency, 256), DataCallback,
                            StateCallback, player) != CUBEB_OK)
      {
        m_stream = nullptr;
        return;
      }
      ok = cubeb_stream_start(m_stream) == CUBEB_OK;
      if (!ok)
      {
        cubeb_stream_destroy(m_stream);
        m_stream = nullptr;
      }
    });
    return ok;
  }

  bool IsOpen() const { return m_stream != nullptr; }

  void Close()
  {
    if (!m_stream)
      return;
    m_worker.Execute([this] {
      cubeb_stream_stop(m_stream);
      cubeb_stream_destroy(m_stream);
    });
    m_stream = nullptr;
    m_context.reset();
  }

private:
  CubebUtils::CoInitSyncWorker m_worker{"VR Menu Sounds"};
  std::shared_ptr<cubeb> m_context;
  cubeb_stream* m_stream = nullptr;
};
#endif

void Run()
{
  Common::SetCurrentThreadName("VR Menu Sounds");
  Player& p = P();
  bool loaded = false;
  int rate = SYNTH_RATE;
  std::array<Clip, CUE_COUNT> cues{};
#ifdef HAVE_CUBEB
  Device device;
  bool device_failed = false;
#endif
  auto last = std::chrono::steady_clock::now();
  std::unique_lock lock(p.mutex);
  while (!p.quit)
  {
#ifdef HAVE_CUBEB
    if (device.IsOpen())
      p.cv.wait_until(lock, last + IDLE, [&p] { return p.quit || p.has_cue || p.prepare; });
    else
#endif
      p.cv.wait(lock, [&p] { return p.quit || p.has_cue || p.prepare; });
    if (p.quit)
      break;
    const bool play = std::exchange(p.has_cue, false);
    const Cue cue = p.pending_cue;
    const bool wanted = play || std::exchange(p.prepare, false);
    lock.unlock();
    if (wanted)
      last = std::chrono::steady_clock::now();
    if (wanted && !loaded)
    {
      loaded = true;
      cues = BuildCues(&rate);
    }
    const std::size_t index = std::min(static_cast<std::size_t>(cue), CUE_COUNT - 1);
#ifdef HAVE_CUBEB
    if (wanted && !device_failed && !device.IsOpen() && !device.Open(&p, rate))
    {
      WARN_LOG_FMT(VIDEO, "VR menu sounds: no audio device");
      device_failed = true;
    }
    if (play && device.IsOpen() && !cues[index].samples.empty())
    {
      std::lock_guard play_lock(p.play_mutex);
      p.playing = {&cues[index], 0};
    }
    if (!wanted && device.IsOpen() && std::chrono::steady_clock::now() - last >= IDLE)
    {
      {
        std::lock_guard play_lock(p.play_mutex);
        p.playing = {};
      }
      device.Close();
    }
#else
    (void)play;
    (void)index;
#endif
    lock.lock();
  }
#ifdef HAVE_CUBEB
  std::lock_guard play_lock(p.play_mutex);
  p.playing = {};
#endif
}

void Signal(bool play, Cue cue)
{
  Player& p = P();
  {
    std::lock_guard lock(p.mutex);
    if (!p.started)
    {
      p.started = true;
      p.quit = false;
      p.thread = std::thread(Run);
    }
    if (play)
    {
      p.has_cue = true;
      p.pending_cue = cue;
    }
    else
    {
      p.prepare = true;
    }
  }
  p.cv.notify_one();
}
}  // namespace

void SetEnabled(bool on)
{
  s_enabled.store(on, std::memory_order_relaxed);
}

bool IsEnabled()
{
  return s_enabled.load(std::memory_order_relaxed);
}

void Prepare()
{
  if (IsEnabled())
    Signal(false, Cue::Click);
}

void Play(Cue cue)
{
  if (IsEnabled())
    Signal(true, cue);
}

void Shutdown()
{
  Player& p = P();
  {
    std::lock_guard lock(p.mutex);
    if (!p.started)
      return;
    p.quit = true;
  }
  p.cv.notify_one();
  if (p.thread.joinable())
    p.thread.join();
  std::lock_guard lock(p.mutex);
  p.started = false;
}

std::optional<Clip> DecodeWav(const std::vector<uint8_t>& bytes, float gain, int max_ms,
                              int fade_ms)
{
  if (bytes.size() < 12 || std::memcmp(bytes.data(), "RIFF", 4) != 0 ||
      std::memcmp(bytes.data() + 8, "WAVE", 4) != 0)
  {
    return std::nullopt;
  }
  int channels = 0, rate = 0, bits = 0, format = 0;
  const uint8_t* data = nullptr;
  std::size_t data_size = 0;
  std::size_t at = 12;
  while (at + 8 <= bytes.size())
  {
    const uint8_t* chunk = bytes.data() + at;
    const std::size_t size = Le32(chunk + 4);
    const std::size_t body = at + 8;
    const std::size_t have = std::min(size, bytes.size() - body);
    if (std::memcmp(chunk, "fmt ", 4) == 0 && have >= 16)
    {
      format = Le16(chunk + 8);
      channels = Le16(chunk + 10);
      rate = static_cast<int>(Le32(chunk + 12));
      bits = Le16(chunk + 22);
      if (format == 0xFFFE && have >= 40)  // WAVE_FORMAT_EXTENSIBLE: the sub-format
        format = Le16(chunk + 32);
    }
    else if (std::memcmp(chunk, "data", 4) == 0)
    {
      data = bytes.data() + body;
      data_size = have;
    }
    at = body + size + (size & 1);
  }
  if (format != 1 || bits != 16 || (channels != 1 && channels != 2) || rate < 8000 ||
      rate > 192000 || !data)
  {
    return std::nullopt;
  }
  const std::size_t frames_in = data_size / (2 * static_cast<std::size_t>(channels));
  const std::size_t max_frames =
      std::max<std::size_t>(1, static_cast<std::size_t>(rate) * std::max(1, max_ms) / 1000);
  const std::size_t frames = std::min(frames_in, max_frames);
  if (frames == 0)
    return std::nullopt;
  const std::size_t fade = std::min<std::size_t>(
      frames, static_cast<std::size_t>(rate) * std::max(0, fade_ms) / 1000);
  Clip clip;
  clip.rate = rate;
  clip.samples.resize(frames * 2);
  for (std::size_t f = 0; f < frames; f++)
  {
    float g = gain;
    if (fade > 0 && f >= frames - fade)
      g *= static_cast<float>(frames - f) / static_cast<float>(fade + 1);
    for (int c = 0; c < 2; c++)
    {
      const int from = channels == 2 ? c : 0;
      const auto s = static_cast<int16_t>(
          Le16(data + (f * static_cast<std::size_t>(channels) + from) * 2));
      const float v = std::round(static_cast<float>(s) * g);
      clip.samples[f * 2 + static_cast<std::size_t>(c)] =
          static_cast<int16_t>(std::clamp(v, -32768.0f, 32767.0f));
    }
  }
  return clip;
}

std::vector<std::string> ClickPaths(const std::string& home, const std::string& xdg_data_home)
{
  constexpr const char* FILE = "/Steam/steamui/sounds/deck_ui_navigation.wav";
  std::vector<std::string> paths;
  if (!xdg_data_home.empty() && xdg_data_home[0] == '/')
    paths.push_back(xdg_data_home + FILE);
  if (!home.empty())
  {
    const std::string local = home + "/.local/share" + FILE;
    if (std::ranges::find(paths, local) == paths.end())
      paths.push_back(local);
    paths.push_back(home + "/.steam/steam/steamui/sounds/deck_ui_navigation.wav");
  }
  return paths;
}

Clip SynthesizeCue(Cue cue, int rate)
{
  rate = std::clamp(rate, 8000, 192000);
  float f0 = 580.0f;
  float f1 = 440.0f;
  int dur_ms = 28;
  float amp = 0.095f;
  switch (cue)
  {
  case Cue::Hover:
    f0 = 920.0f;
    f1 = 860.0f;
    dur_ms = 14;
    amp = 0.042f;
    break;
  case Cue::ToggleOn:
    f0 = 520.0f;
    f1 = 780.0f;
    dur_ms = 34;
    amp = 0.088f;
    break;
  case Cue::ToggleOff:
    f0 = 660.0f;
    f1 = 430.0f;
    dur_ms = 34;
    amp = 0.085f;
    break;
  case Cue::Tab:
    f0 = 460.0f;
    f1 = 640.0f;
    dur_ms = 32;
    amp = 0.085f;
    break;
  case Cue::Back:
    f0 = 480.0f;
    f1 = 340.0f;
    dur_ms = 30;
    amp = 0.082f;
    break;
  case Cue::Click:
  default:
    break;
  }

  const std::size_t frames = std::max<std::size_t>(
      1, static_cast<std::size_t>(rate) * static_cast<std::size_t>(dur_ms) / 1000u);
  Clip clip;
  clip.rate = rate;
  clip.samples.resize(frames * 2);
  constexpr float TWO_PI = 6.2831853071795864769f;
  float phase = 0.0f;
  const float inv_rate = 1.0f / static_cast<float>(rate);
  const std::size_t attack = std::max<std::size_t>(1, frames / 10u);
  for (std::size_t i = 0; i < frames; ++i)
  {
    const float u = static_cast<float>(i) / static_cast<float>(frames);
    const float freq = f0 + (f1 - f0) * u;
    phase += TWO_PI * freq * inv_rate;
    float env = std::exp(-5.2f * u);
    if (i < attack)
    {
      const float a = static_cast<float>(i) / static_cast<float>(attack);
      env *= 0.5f - 0.5f * std::cos(3.14159265f * a);
    }
    // A soft fade over the last 15%, so that it never ends in a pop.
    if (u > 0.85f)
      env *= (1.0f - u) / 0.15f;
    const float tone = std::sin(phase) + 0.18f * std::sin(phase * 2.0f);
    const float v = std::round(tone * env * amp * 32767.0f);
    const auto s = static_cast<int16_t>(std::clamp(v, -32768.0f, 32767.0f));
    clip.samples[i * 2] = s;
    clip.samples[i * 2 + 1] = s;
  }
  return clip;
}
}  // namespace FrameXr::UiSound
