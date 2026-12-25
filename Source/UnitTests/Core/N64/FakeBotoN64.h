// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

#include <boto/boto_n64.h>

// How the stand-in for libboto-n64 is to behave, and what it was asked. fake_n64_control() is its
// own symbol, for the tests.
struct FakeN64Control
{
  std::atomic<bool> refuse_open{false};
  std::atomic<int> open_ms{0};       // how long opening takes
  std::atomic<int> stop_after{-1};   // the frame after which the game stops by itself, -1 never
  std::atomic<int> rumble_port{-1};  // its motor is on
  std::atomic<double> frame_rate{60.0};
  std::atomic<int> game{1};  // a state is only for the same one

  std::atomic<int> opens{0};
  std::atomic<int> closes{0};
  std::atomic<int> frames{0};
  std::atomic<int> frame{0};  // of the game's own time, which a state and a reset change
  std::atomic<int> resets{0};
  unsigned char memory[64] = {1, 2, 3, 4, 5, 6, 7, 8};
  std::atomic<bool> wrong_thread{false};  // not every call came from the thread that opened it
  std::atomic<std::uint32_t> rom_start{0};
  std::atomic<std::size_t> rom_size{0};
  std::atomic<int> connected_at_open{0};
  std::atomic<int> connected[4]{};
  std::atomic<int> buttons[4]{};
  std::atomic<int> stick_x[4]{};
  std::atomic<int> stick_y[4]{};

  std::atomic<int> cheat_calls{0};
  std::atomic<int> cheats{0};                   // that are on
  std::atomic<int> cheat_lines{0};              // of all of them
  std::atomic<std::uint32_t> cheat_address{0};  // the last line's
  std::atomic<std::uint32_t> cheat_value{0};
};
