// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// Stands in for libboto-n64: counts frames, plays a tone whose rate changes, reads the pads and
// writes a "save" as it closes. It has no picture.

#include "FakeBotoN64.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
// boto_n64.h declares them without dllexport, and MSVC takes no other linkage after that.
#define EXPORT extern "C"
#pragma comment(linker, "/EXPORT:fake_n64_control")
#pragma comment(linker, "/EXPORT:boto_n64_api")
#pragma comment(linker, "/EXPORT:boto_n64_open")
#pragma comment(linker, "/EXPORT:boto_n64_run_frame")
#pragma comment(linker, "/EXPORT:boto_n64_save_state")
#pragma comment(linker, "/EXPORT:boto_n64_load_state")
#pragma comment(linker, "/EXPORT:boto_n64_memory")
#pragma comment(linker, "/EXPORT:boto_n64_reset")
#pragma comment(linker, "/EXPORT:boto_n64_set_cheats")
#pragma comment(linker, "/EXPORT:boto_n64_error")
#pragma comment(linker, "/EXPORT:boto_n64_frame_rate")
#pragma comment(linker, "/EXPORT:boto_n64_close")
#else
#define EXPORT extern "C" __attribute__((visibility("default")))
#endif

#ifndef FAKE_N64_API
#define FAKE_N64_API BOTO_N64_API
#endif

struct BotoN64
{
  BotoN64Host host;
  std::string save_dir;
  std::string error;
  std::thread::id thread;
  int frame = 0;
  int rumbling = -1;
  double phase = 0;
};

static FakeN64Control s_control;

// The same for a run of Boto itself with this library beside it.
static void ReadEnvironment()
{
  if (const char* const value = std::getenv("FAKE_N64_REFUSE_OPEN"))
    s_control.refuse_open = std::atoi(value) != 0;
  if (const char* const value = std::getenv("FAKE_N64_OPEN_MS"))
    s_control.open_ms = std::atoi(value);
  if (const char* const value = std::getenv("FAKE_N64_STOP_AFTER"))
    s_control.stop_after = std::atoi(value);
}

static void CheckThread(const BotoN64* n64)
{
  if (n64->thread != std::this_thread::get_id())
    s_control.wrong_thread = true;
}

EXPORT FakeN64Control* fake_n64_control()
{
  return &s_control;
}

EXPORT int boto_n64_api(void)
{
  return FAKE_N64_API;
}

EXPORT BotoN64* boto_n64_open(const BotoN64Host* host, const BotoN64Vulkan*, const BotoN64Video*,
                              const void* rom, size_t rom_size, const char* save_dir, char* error,
                              size_t error_size)
{
  ReadEnvironment();
  std::this_thread::sleep_for(std::chrono::milliseconds(s_control.open_ms));
  if (s_control.refuse_open)
  {
    std::snprintf(error, error_size, "refused by the test");
    return nullptr;
  }
  const auto* const bytes = static_cast<const unsigned char*>(rom);
  s_control.rom_start = bytes[0] << 24 | bytes[1] << 16 | bytes[2] << 8 | bytes[3];
  s_control.rom_size = rom_size;
  BotoN64Pad pad{};
  s_control.connected_at_open = host->read_pad(host->user, 0, &pad);
  ++s_control.opens;
  host->log(host->user, 3, "fake: opened");
  return new BotoN64{.host = *host, .save_dir = save_dir, .thread = std::this_thread::get_id()};
}

EXPORT int boto_n64_run_frame(BotoN64* n64)
{
  CheckThread(n64);
  if (s_control.stop_after >= 0 && n64->frame >= s_control.stop_after)
  {
    n64->error = "stopped by the test";
    return 0;
  }

  for (int port = 0; port < 4; ++port)
  {
    BotoN64Pad pad{};
    s_control.connected[port] = n64->host.read_pad(n64->host.user, port, &pad);
    s_control.buttons[port] = pad.buttons;
    s_control.stick_x[port] = pad.stick_x;
    s_control.stick_y[port] = pad.stick_y;
  }

  if (const int port = s_control.rumble_port; port != n64->rumbling)
  {
    if (n64->rumbling >= 0)
      n64->host.rumble(n64->host.user, n64->rumbling, 0);
    if (port >= 0)
      n64->host.rumble(n64->host.user, port, 1);
    n64->rumbling = port;
  }

  // 440 Hz, at another rate every five seconds.
  const uint32_t rate = n64->frame / 300 % 2 == 0 ? 32000 : 22050;
  std::vector<int16_t> tone(static_cast<size_t>(rate / s_control.frame_rate) * 2);
  for (size_t i = 0; i < tone.size(); i += 2)
  {
    n64->phase = std::fmod(n64->phase + 440.0 / rate, 1.0);
    tone[i] = tone[i + 1] = static_cast<int16_t>(3000 * std::sin(n64->phase * 6.283185307));
  }
  n64->host.audio(n64->host.user, tone.data(), tone.size() / 2, rate);

  ++s_control.frames;
  s_control.frame = ++n64->frame;
  if (n64->frame % 60 == 0)
  {
    char text[160];
    std::snprintf(text, sizeof(text), "fake: frame %d, pads %d%d%d%d, first %04x %d %d", n64->frame,
                  s_control.connected[0].load(), s_control.connected[1].load(),
                  s_control.connected[2].load(), s_control.connected[3].load(),
                  s_control.buttons[0].load(), s_control.stick_x[0].load(),
                  s_control.stick_y[0].load());
    n64->host.log(n64->host.user, 3, text);
  }
  return 1;
}

namespace
{
struct State
{
  char magic[4];
  int version;
  int game;
  int frame;
  double phase;
  unsigned long long check;  // of all before
};

unsigned long long GetCheck(const State& state)
{
  const auto* const bytes = reinterpret_cast<const unsigned char*>(&state);
  unsigned long long check = 7;
  for (size_t i = 0; i < offsetof(State, check); ++i)
    check = check * 31 + bytes[i];
  return check;
}
}  // namespace

EXPORT size_t boto_n64_save_state(BotoN64* n64, void* state, size_t size)
{
  CheckThread(n64);
  if (!state || size < sizeof(State))
    return sizeof(State);
  auto* const out = static_cast<State*>(state);
  *out = {{'F', 'A', 'K', 'E'}, 1, s_control.game, n64->frame, n64->phase, 0};
  out->check = GetCheck(*out);
  return sizeof(State);
}

EXPORT int boto_n64_load_state(BotoN64* n64, const void* state, size_t size)
{
  CheckThread(n64);
  const auto* const in = static_cast<const State*>(state);
  if (size != sizeof(State) || in->magic[0] != 'F' || in->check != GetCheck(*in))
    return BOTO_N64_STATE_DAMAGED;
  if (in->version != 1)
    return BOTO_N64_STATE_OTHER_VERSION;
  if (in->game != s_control.game)
    return BOTO_N64_STATE_OTHER_GAME;
  n64->frame = in->frame;
  n64->phase = in->phase;
  s_control.frame = n64->frame;
  n64->host.log(n64->host.user, 3, "fake: state loaded");
  return BOTO_N64_STATE_LOADED;
}

EXPORT const void* boto_n64_memory(BotoN64*, size_t* size)
{
  *size = sizeof(s_control.memory);
  return s_control.memory;
}

EXPORT int boto_n64_reset(BotoN64* n64)
{
  CheckThread(n64);
  n64->frame = 0;
  s_control.frame = 0;
  ++s_control.resets;
  n64->host.log(n64->host.user, 3, "fake: reset");
  return 1;
}

EXPORT int boto_n64_set_cheats(BotoN64* n64, const BotoN64Cheat* cheats, size_t count)
{
  CheckThread(n64);
  int lines = 0;
  for (size_t i = 0; i < count; ++i)
  {
    for (size_t line = 0; line < cheats[i].count; ++line, ++lines)
    {
      s_control.cheat_address = cheats[i].codes[line].address;
      s_control.cheat_value = cheats[i].codes[line].value;
    }
  }
  s_control.cheat_lines = lines;
  s_control.cheats = static_cast<int>(count);
  ++s_control.cheat_calls;
  return 1;
}

EXPORT const char* boto_n64_error(const BotoN64* n64)
{
  return n64->error.empty() ? nullptr : n64->error.c_str();
}

EXPORT double boto_n64_frame_rate(const BotoN64*)
{
  return s_control.frame_rate;
}

EXPORT void boto_n64_close(BotoN64* n64)
{
  CheckThread(n64);
  if (std::FILE* const file = std::fopen((n64->save_dir + "fake.sav").c_str(), "wb"))
  {
    std::fprintf(file, "%d", n64->frame);
    std::fclose(file);
  }
  n64->host.log(n64->host.user, 3, "fake: closed");
  ++s_control.closes;
  delete n64;
}
