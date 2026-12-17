// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// SPDX-License-Identifier: GPL-3.0-or-later

// The unlock sound, on the same design as ui_sound.cpp (its cue thread and cubeb stream, which
// stays open while sounds play and for ten seconds after), with its own context and no emulator
// code. The file is read on the thread, never on the caller's.

#include "VideoCommon/VR/FrameUI/achievement_sound.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>

#ifdef HAVE_CUBEB
#include <cubeb/cubeb.h>
#endif

#ifdef _WIN32
#include <objbase.h>
#endif

namespace FrameXr::Achievements::Sound {

namespace {

constexpr int kRate = 48000;
constexpr int kReadMs = 10000;  // of a file
constexpr int kMaxMs = 6000;   // its sound is cut here
constexpr int kFadeMs = 200;   // and fades over its last part
constexpr std::size_t kVoices = 8;
constexpr auto kIdle = std::chrono::seconds(10);
constexpr float kPi = 3.14159265f;

std::atomic<bool> g_enabled{true};
std::atomic<float> g_volume{0.5f};

uint32_t Le32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | static_cast<uint32_t>(p[1]) << 8 |
           static_cast<uint32_t>(p[2]) << 16 | static_cast<uint32_t>(p[3]) << 24;
}

uint16_t Le16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0] | p[1] << 8);
}

// One sound playing: its samples and how far it has got. Under play_mutex.
struct Voice {
    const int16_t* data = nullptr;
    std::size_t size = 0;
    std::size_t at = 0;
};

struct State {
    std::mutex mutex;
    std::condition_variable cv;
    std::thread thread;
    bool started = false;
    bool quit = false;
    bool load_pending = false;
    std::string load_path;
    int plays = 0;

    std::mutex play_mutex;
    std::array<Voice, kVoices> voices{};
    std::shared_ptr<const Clip> clip; // the thread's; the voices point into it
};

// Never destroyed: a thread still running at exit must not meet a destroyed std::thread.
State& S() {
    static State* s = new State;
    return *s;
}

std::shared_ptr<const Clip> LoadOrSynth(const std::string& path) {
    if (!path.empty()) {
        std::ifstream f(path, std::ios::binary);
        if (f) {
            const std::vector<uint8_t> bytes{std::istreambuf_iterator<char>(f),
                                             std::istreambuf_iterator<char>()};
            if (auto clip = DecodeWav(bytes, 1.0f, kReadMs, 0)) {
                return std::make_shared<const Clip>(Tidy(std::move(*clip), kMaxMs, kFadeMs));
            }
        }
    }
    return std::make_shared<const Clip>(SynthesizeUnlock(kRate));
}

#ifdef HAVE_CUBEB
long DataCallback(cubeb_stream*, void* user, const void*, void* out, long frames) {
    State& s = *static_cast<State*>(user);
    auto* samples = static_cast<int16_t*>(out);
    const std::size_t wanted = static_cast<std::size_t>(frames) * 2;
    const float volume = g_volume.load(std::memory_order_relaxed);
    std::lock_guard lock(s.play_mutex);
    for (std::size_t i = 0; i < wanted; ++i) {
        float sum = 0.0f;
        for (Voice& v : s.voices) {
            if (v.data && v.at < v.size) {
                sum += static_cast<float>(v.data[v.at++]);
                if (v.at >= v.size) {
                    v.data = nullptr;
                }
            }
        }
        const float value = std::round(sum * volume);
        samples[i] = static_cast<int16_t>(std::clamp(value, -32768.0f, 32767.0f));
    }
    return frames;
}

void StateCallback(cubeb_stream*, void*, cubeb_state) {}

// The output stream, and the context it runs on (its own: this is not the emulator's).
class Device {
public:
    ~Device() { Close(); }

    bool Open(State* state, int rate) {
        if (m_stream) {
            return true;
        }
        if (!m_context && cubeb_init(&m_context, "Boto VR Achievements", nullptr) != CUBEB_OK) {
            m_context = nullptr;
            return false;
        }
        cubeb_stream_params params{};
        params.rate = static_cast<uint32_t>(rate);
        params.channels = 2;
        params.format = CUBEB_SAMPLE_S16NE;
        params.layout = CUBEB_LAYOUT_STEREO;
        uint32_t latency = 0;
        if (cubeb_get_min_latency(m_context, &params, &latency) != CUBEB_OK) {
            latency = 512;
        }
        if (cubeb_stream_init(m_context, &m_stream, "Boto VR Achievements", nullptr, nullptr,
                              nullptr, &params, std::max<uint32_t>(latency, 256), DataCallback,
                              StateCallback, state) != CUBEB_OK) {
            m_stream = nullptr;
            return false;
        }
        m_rate = rate;
        if (cubeb_stream_start(m_stream) != CUBEB_OK) {
            cubeb_stream_destroy(m_stream);
            m_stream = nullptr;
            return false;
        }
        return true;
    }

    bool IsOpen() const { return m_stream != nullptr; }
    int Rate() const { return m_rate; }

    void Close() {
        if (m_stream) {
            cubeb_stream_stop(m_stream);
            cubeb_stream_destroy(m_stream);
            m_stream = nullptr;
        }
        if (m_context) {
            cubeb_destroy(m_context);
            m_context = nullptr;
        }
    }

private:
    cubeb* m_context = nullptr;
    cubeb_stream* m_stream = nullptr;
    int m_rate = 0;
};
#endif

void Run() {
    State& s = S();
#ifdef _WIN32
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
#endif
#ifdef HAVE_CUBEB
    Device device;
#endif
    auto last = std::chrono::steady_clock::now();
    std::unique_lock lock(s.mutex);
    while (!s.quit) {
#ifdef HAVE_CUBEB
        if (device.IsOpen()) {
            s.cv.wait_until(lock, last + kIdle,
                            [&s] { return s.quit || s.load_pending || s.plays > 0; });
        } else {
            s.cv.wait(lock, [&s] { return s.quit || s.load_pending || s.plays > 0; });
        }
#else
        s.cv.wait(lock, [&s] { return s.quit || s.load_pending || s.plays > 0; });
#endif
        if (s.quit) {
            break;
        }
        const bool load = std::exchange(s.load_pending, false);
        const std::string path = s.load_path;
        const int plays = std::exchange(s.plays, 0);
        lock.unlock();

        if (load || !s.clip) {
            auto clip = LoadOrSynth(path);
            std::lock_guard play_lock(s.play_mutex);
            s.voices = {};
            s.clip = std::move(clip);
        }
        if (load || plays > 0) {
            last = std::chrono::steady_clock::now();
        }
#ifdef HAVE_CUBEB
        if (load || plays > 0) {
            if (device.IsOpen() && device.Rate() != s.clip->rate) {
                std::lock_guard play_lock(s.play_mutex);
                s.voices = {};
                device.Close();
            }
            device.Open(&s, s.clip->rate);
        }
        if (plays > 0 && device.IsOpen()) {
            std::lock_guard play_lock(s.play_mutex);
            for (int k = 0; k < plays; ++k) {
                Voice* slot = std::find_if(s.voices.begin(), s.voices.end(),
                                           [](const Voice& v) { return v.data == nullptr; });
                if (slot == s.voices.end()) {
                    slot = s.voices.begin(); // all busy: the oldest-looking one gives way
                }
                *slot = Voice{s.clip->samples.data(), s.clip->samples.size(), 0};
            }
        }
        if (!load && plays == 0 && device.IsOpen() &&
            std::chrono::steady_clock::now() - last >= kIdle) {
            std::lock_guard play_lock(s.play_mutex);
            s.voices = {};
            device.Close();
        }
#else
        (void)plays;
#endif
        lock.lock();
    }
#ifdef HAVE_CUBEB
    std::lock_guard play_lock(s.play_mutex);
    s.voices = {};
#endif
}

} // namespace

Clip SynthesizeUnlock(int rate) {
    rate = std::clamp(rate, 8000, 192000);
    // Two notes, a fourth apart and rising: C6 then G6, the second starting as the first rings.
    struct Note {
        float freq;
        float start_s;
        float dur_s;
    };
    constexpr std::array<Note, 2> notes{{{1046.5f, 0.00f, 0.26f}, {1568.0f, 0.12f, 0.33f}}};
    constexpr float kTotalS = 0.45f;
    constexpr float kNoteAmp = 0.34f;
    const auto frames = static_cast<std::size_t>(std::lround(kTotalS * static_cast<float>(rate)));
    Clip clip;
    clip.rate = rate;
    clip.samples.assign(frames * 2, 0);
    const float dt = 1.0f / static_cast<float>(rate);
    const std::size_t fade_frames = std::max<std::size_t>(1, frames / 8);
    for (std::size_t i = 0; i < frames; ++i) {
        const float t = static_cast<float>(i) * dt;
        float v = 0.0f;
        for (const Note& note : notes) {
            const float local = t - note.start_s;
            if (local < 0.0f || local >= note.dur_s) {
                continue;
            }
            // A soft attack, then a bell-like decay with a little of the octave above.
            const float attack = std::min(1.0f, local / 0.006f);
            const float env = attack * std::exp(-local * 7.0f);
            const float phase = 2.0f * kPi * note.freq * local;
            v += kNoteAmp * env * (std::sin(phase) + 0.25f * std::sin(2.0f * phase));
        }
        if (i >= frames - fade_frames) {
            v *= static_cast<float>(frames - i) / static_cast<float>(fade_frames);
        }
        const auto s = static_cast<int16_t>(
            std::clamp(std::round(v * 32767.0f), -32768.0f, 32767.0f));
        clip.samples[i * 2] = s;
        clip.samples[i * 2 + 1] = s;
    }
    return clip;
}

std::optional<Clip> DecodeWav(const std::vector<uint8_t>& bytes, float gain, int max_ms,
                              int fade_ms) {
    if (bytes.size() < 12 || std::memcmp(bytes.data(), "RIFF", 4) != 0 ||
        std::memcmp(bytes.data() + 8, "WAVE", 4) != 0) {
        return std::nullopt;
    }
    int channels = 0, rate = 0, bits = 0, format = 0;
    const uint8_t* data = nullptr;
    std::size_t data_size = 0;
    std::size_t at = 12;
    while (at + 8 <= bytes.size()) {
        const uint8_t* chunk = bytes.data() + at;
        const std::size_t size = Le32(chunk + 4);
        const std::size_t body = at + 8;
        const std::size_t have = std::min(size, bytes.size() - body);
        if (std::memcmp(chunk, "fmt ", 4) == 0 && have >= 16) {
            format = Le16(chunk + 8);
            channels = Le16(chunk + 10);
            rate = static_cast<int>(Le32(chunk + 12));
            bits = Le16(chunk + 22);
            if (format == 0xFFFE && have >= 40) { // WAVE_FORMAT_EXTENSIBLE: the sub-format
                format = Le16(chunk + 32);
            }
        } else if (std::memcmp(chunk, "data", 4) == 0) {
            data = bytes.data() + body;
            data_size = have;
        }
        at = body + size + (size & 1);
    }
    if (format != 1 || bits != 16 || (channels != 1 && channels != 2) || rate < 8000 ||
        rate > 192000 || !data) {
        return std::nullopt;
    }
    const std::size_t frames_in = data_size / (2 * static_cast<std::size_t>(channels));
    const std::size_t max_frames =
        std::max<std::size_t>(1, static_cast<std::size_t>(rate) * std::max(1, max_ms) / 1000);
    const std::size_t frames = std::min(frames_in, max_frames);
    if (frames == 0) {
        return std::nullopt;
    }
    const std::size_t fade = std::min<std::size_t>(
        frames, static_cast<std::size_t>(rate) * std::max(0, fade_ms) / 1000);
    Clip clip;
    clip.rate = rate;
    clip.samples.resize(frames * 2);
    for (std::size_t f = 0; f < frames; ++f) {
        float g = gain;
        if (fade > 0 && f >= frames - fade) {
            g *= static_cast<float>(frames - f) / static_cast<float>(fade + 1);
        }
        for (int c = 0; c < 2; ++c) {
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

Clip Tidy(Clip clip, int max_ms, int fade_ms) {
    const std::size_t frames_in = clip.samples.size() / 2;
    const auto loud = [&](std::size_t f) {
        return std::max(std::abs(static_cast<int>(clip.samples[f * 2])),
                        std::abs(static_cast<int>(clip.samples[f * 2 + 1])));
    };
    int peak = 0;
    for (std::size_t f = 0; f < frames_in; ++f) {
        peak = std::max(peak, loud(f));
    }
    if (peak == 0 || clip.rate <= 0) {
        return clip;
    }
    std::size_t first = 0;
    while (loud(first) * 50 < peak) {
        ++first;
    }
    first -= std::min(first, static_cast<std::size_t>(clip.rate) / 200); // 5 ms before it
    clip.samples.erase(clip.samples.begin(),
                       clip.samples.begin() + static_cast<std::ptrdiff_t>(first * 2));
    const auto ms = [&](int n) {
        return static_cast<std::size_t>(clip.rate) * static_cast<std::size_t>(std::max(0, n)) / 1000;
    };
    const std::size_t whole = clip.samples.size() / 2;
    const std::size_t frames = std::min(whole, std::max<std::size_t>(1, ms(max_ms)));
    clip.samples.resize(frames * 2);

    // The loudest tenth of a second is what one hears as its loudness.
    constexpr float kLoudness = 0.18f * 32768.0f;
    const std::size_t window = std::min(frames, std::max<std::size_t>(1, ms(100)));
    double sum = 0.0, most = 0.0;
    const auto power = [&](std::size_t f) {
        const double l = clip.samples[f * 2], r = clip.samples[f * 2 + 1];
        return (l * l + r * r) * 0.5;
    };
    for (std::size_t f = 0; f < frames; ++f) {
        sum += power(f);
        if (f >= window) {
            sum -= power(f - window);
        }
        most = std::max(most, sum);
    }
    const float rms = static_cast<float>(std::sqrt(most / static_cast<double>(window)));
    const float gain = std::min(rms > 0.0f ? kLoudness / rms : 1.0f,
                                0.95f * 32768.0f / static_cast<float>(peak));
    const std::size_t fade = std::min(frames, ms(fade_ms));
    for (std::size_t f = 0; f < frames; ++f) {
        float g = gain;
        if (frames < whole && f >= frames - fade) {
            g *= static_cast<float>(frames - f) / static_cast<float>(fade + 1);
        }
        for (std::size_t c = 0; c < 2; ++c) {
            auto& s = clip.samples[f * 2 + c];
            s = static_cast<int16_t>(std::lround(static_cast<float>(s) * g));
        }
    }
    return clip;
}

void SetEnabled(bool on) {
    g_enabled.store(on, std::memory_order_relaxed);
}

bool IsEnabled() {
    return g_enabled.load(std::memory_order_relaxed);
}

void SetVolume(float volume) {
    g_volume.store(std::clamp(volume, 0.0f, 1.0f), std::memory_order_relaxed);
}

float Volume() {
    return g_volume.load(std::memory_order_relaxed);
}

void Prepare(const std::string& wav_path) {
    State& s = S();
    {
        std::lock_guard lock(s.mutex);
        if (!s.started) {
            s.started = true;
            s.quit = false;
            s.thread = std::thread(Run);
        }
        s.load_pending = true;
        s.load_path = wav_path;
    }
    s.cv.notify_one();
}

void PlayUnlock() {
    if (!IsEnabled()) {
        return;
    }
    State& s = S();
    {
        std::lock_guard lock(s.mutex);
        if (!s.started) {
            s.started = true;
            s.quit = false;
            s.thread = std::thread(Run);
        }
        ++s.plays;
    }
    s.cv.notify_one();
}

void Shutdown() {
    State& s = S();
    {
        std::lock_guard lock(s.mutex);
        if (!s.started) {
            return;
        }
        s.quit = true;
    }
    s.cv.notify_one();
    if (s.thread.joinable()) {
        s.thread.join();
    }
    std::lock_guard lock(s.mutex);
    s.started = false;
}

} // namespace FrameXr::Achievements::Sound
