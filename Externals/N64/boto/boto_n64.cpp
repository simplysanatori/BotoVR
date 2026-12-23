/* Copyright 2026 Boto VR
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * boto_n64.h over mupen64plus-core. Its main loop doesn't return until the game ends, so it has a
 * thread of its own, which stands still between two calls of boto_n64_run_frame(). Pads are read
 * before a frame, and sound and rumble are handed over after it, so that Boto VR is only called on its
 * own thread. */

/* These names are the ones that can be seen; everything else is built hidden. */
#pragma GCC visibility push(default)
#include "boto_n64.h"
#pragma GCC visibility pop

#ifdef __linux__
#include <pthread.h>
#endif

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#define XXH_INLINE_ALL
#include "xxhash.h"

#include "boto_core.h"
#include "main/savestates.h"

#ifdef BOTO_N64_HAS_VIDEO
#include "video.h"
#endif

namespace
{
constexpr int PORTS = 4;
/* A frame can take seconds while shaders are made, never this long. */
constexpr std::chrono::seconds FRAME_LIMIT{15};
constexpr std::chrono::seconds CLOSE_LIMIT{5};
/* How many frames the game may go on to get to where a state can be saved or loaded. */
constexpr int WHOLE_LIMIT = 10;

/* In front of mupen64plus' own state. */
struct StateHeader
{
  char magic[8];
  uint32_t version;
  uint32_t reserved;
  uint64_t size; /* without this header */
  uint64_t hash; /* a damaged state must not get into the console */
};
constexpr char STATE_MAGIC[8] = {'B', 'O', 'T', 'O', ' ', 'N', '6', '4'};
constexpr uint32_t STATE_VERSION = 1;

struct Sound
{
  uint32_t rate;
  std::vector<int16_t> samples;
};

/* Shared with the game's thread, which can outlive BotoN64 when it hangs. */
struct Game
{
  std::vector<uint8_t> rom;
  std::string save_dir;
  bool has_vulkan = false;
  BotoN64Vulkan vulkan{};
  BotoN64Video video{};

  std::mutex log_lock;
  BotoN64Host host{}; /* log only on other threads, under log_lock */

  std::mutex lock;
  std::condition_variable changed;
  bool started = false;  /* up to the first instruction */
  bool wanted = false;   /* a frame is */
  bool closing = false;
  bool finished = false; /* the thread has nothing left to do */
  std::function<void()> job; /* for the game's thread while it stands still */
  bool whole = false; /* it stands where a state can be saved or loaded */
  std::string error;
  int frames_per_second = 60;

  /* Only touched by whichever side runs: the caller while the game stands still, or the game. */
  BotoN64Pad pads[PORTS]{};
  bool plugged[PORTS]{};
  std::vector<Sound> sounds;
  int rumble[PORTS] = {-1, -1, -1, -1};
  bool failed = false;
  bool video_open = false;
  std::string video_error;
  std::set<std::string> cheats; /* all that the core was given, by name: their own lines */
};

std::mutex s_open_lock;
bool s_open = false; /* also while a game hangs that was closed */
Game* s_game = nullptr; /* the one that runs: mupen64plus-core is all globals */

void Log(Game& game, int level, const char* text)
{
  std::lock_guard guard(game.log_lock);
  if (game.host.log)
    game.host.log(game.host.user, level, text);
}

void ReadPads(Game& game)
{
  for (int i = 0; i < PORTS; ++i)
  {
    game.pads[i] = {};
    game.plugged[i] = game.host.read_pad && game.host.read_pad(game.host.user, i, &game.pads[i]) != 0;
  }
}

/* Runs `job` on the game's thread, which stands still and has the lock meanwhile. */
void RunJob(Game& game, std::unique_lock<std::mutex>& guard, std::function<void()> job)
{
  game.job = std::move(job);
  game.changed.notify_all();
  game.changed.wait(guard, [&] { return !game.job; });
}

void HandOver(Game& game)
{
  for (const Sound& sound : game.sounds)
  {
    if (game.host.audio)
      game.host.audio(game.host.user, sound.samples.data(), sound.samples.size() / 2, sound.rate);
  }
  game.sounds.clear();
  for (int i = 0; i < PORTS; ++i)
  {
    if (game.rumble[i] >= 0 && game.host.rumble)
      game.host.rumble(game.host.user, i, game.rumble[i]);
    game.rumble[i] = -1;
  }
}

/* The game can't go on: it ends at the next interrupt, and until then nothing is drawn. */
void Fail(Game& game, const char* why)
{
  if (game.failed)
    return;
  game.failed = true;
  game.video_error = why;
  boto_core_stop(game.video_error.c_str());
}

/* Without a picture: says that the RDP is done, as the games wait for that. */
void NoPicture(const GFX_INFO& info)
{
  *info.MI_INTR_REG |= 0x20;
}
GFX_INFO s_gfx_info;

/* C++ must not throw through the core's C. */
template <typename F>
void Draw(F&& draw)
{
  Game& game = *s_game;
  if (game.failed)
    return;
  if (!game.video_open)
  {
    draw(false);
    return;
  }
  try
  {
    draw(true);
#ifdef BOTO_N64_HAS_VIDEO
    if (const char* why = boto_video_error())
      Fail(game, why);
#endif
  }
  catch (const std::exception& e)
  {
    Log(game, 1, e.what());
    Fail(game, "The game's picture can't be drawn.");
  }
}

void GameThread(std::shared_ptr<Game> game)
{
#ifdef __linux__
  pthread_setname_np(pthread_self(), "N64");
#endif
  const char* why = boto_core_run(game->rom.data(), game->rom.size(), game->save_dir.c_str());
  std::string error = why ? why : "";
  {
    std::lock_guard guard(game->lock);
    /* No N64 game turns itself off: the core does that at an instruction that doesn't exist. */
    if (error.empty() && !game->closing)
      error = "The game has crashed.";
    if (game->error.empty())
      game->error = error;
  }
  if (!error.empty())
    Log(*game, 1, error.c_str());
  s_game = nullptr;
  {
    std::lock_guard guard(s_open_lock);
    s_open = false;
  }
  std::lock_guard guard(game->lock);
  game->finished = true;
  game->changed.notify_all();
}
}  // namespace

struct BotoN64
{
  std::shared_ptr<Game> game;
  std::thread thread;
  std::string error;
  bool hangs = false;
};

extern "C" {

void boto_host_log(int level, const char* text)
{
  if (s_game)
    Log(*s_game, level, text);
}

int boto_host_video_open(GFX_INFO info)
{
  Game& game = *s_game;
  s_gfx_info = info;
  if (!game.has_vulkan)
    return 1;
#ifdef BOTO_N64_HAS_VIDEO
  char error[512] = "";
  game.video_open = true;
  try
  {
    if (boto_video_open(&game.vulkan, &game.video, info, boto_host_log, error, sizeof(error)))
      return 1;
  }
  catch (const std::exception& e)
  {
    Log(game, 1, e.what());
  }
  Fail(game, error[0] ? error : "The game's picture can't be drawn.");
#else
  Fail(game, "This copy of the Nintendo 64 part can't draw.");
#endif
  return 0;
}

void boto_host_video_close()
{
#ifdef BOTO_N64_HAS_VIDEO
  if (s_game->video_open)
    boto_video_close();
#endif
  s_game->video_open = false;
}

void boto_host_dlist()
{
  Draw([](bool picture) {
#ifdef BOTO_N64_HAS_VIDEO
    if (picture)
      return boto_video_dlist();
#endif
    NoPicture(s_gfx_info);
  });
}

void boto_host_rdplist()
{
  Draw([](bool picture) {
#ifdef BOTO_N64_HAS_VIDEO
    if (picture)
      return boto_video_rdplist();
#endif
    *s_gfx_info.DPC_START_REG = *s_gfx_info.DPC_CURRENT_REG = *s_gfx_info.DPC_END_REG;
    NoPicture(s_gfx_info);
  });
}

void boto_host_vi()
{
  Draw([](bool picture) {
#ifdef BOTO_N64_HAS_VIDEO
    if (picture)
      boto_video_vi();
#endif
  });
}

void boto_host_audio(const uint32_t* words, size_t frames, uint32_t rate)
{
  Game& game = *s_game;
  if (frames == 0 || rate == 0)
    return;
  if (game.sounds.empty() || game.sounds.back().rate != rate)
    game.sounds.push_back({rate, {}});
  std::vector<int16_t>& out = game.sounds.back().samples;
  out.reserve(out.size() + frames * 2);
  for (size_t i = 0; i < frames; ++i)
  {
    out.push_back(int16_t(words[i] >> 16));
    out.push_back(int16_t(words[i] & 0xffff));
  }
}

int boto_host_pad(int port, uint32_t* keys)
{
  const Game& game = *s_game;
  const BotoN64Pad& pad = game.pads[port];
  /* The two bits above the buttons would make the core change the pak. */
  *keys = (pad.buttons & 0x3fffu) | (uint32_t(uint8_t(pad.stick_x)) << 16) |
          (uint32_t(uint8_t(pad.stick_y)) << 24);
  return game.plugged[port] ? 1 : 0;
}

void boto_host_rumble(int port, int on)
{
  s_game->rumble[port] = on;
}

void boto_host_started(int frames_per_second)
{
  Game& game = *s_game;
  std::unique_lock guard(game.lock);
  game.frames_per_second = frames_per_second;
  game.started = true;
  game.changed.notify_all();
  game.changed.wait(guard, [&] { return game.wanted || game.closing; });
}

void boto_host_frame(int whole)
{
  Game& game = *s_game;
  std::unique_lock guard(game.lock);
  game.wanted = false;
  game.whole = whole != 0;
  game.changed.notify_all();
  while (true)
  {
    game.changed.wait(guard, [&] { return game.wanted || game.closing || game.job; });
    if (!game.job)
      break;
    game.job();
    game.job = nullptr;
    game.changed.notify_all();
  }
  game.whole = false;
  if (game.closing)
    boto_core_stop(nullptr);
}

BotoN64* boto_n64_open(const BotoN64Host* host, const BotoN64Vulkan* vulkan, const BotoN64Video* video,
                       const void* rom, size_t rom_size, const char* save_dir, char* error,
                       size_t error_size)
{
  const auto fail = [&](const std::string& why) -> BotoN64* {
    if (error && error_size)
      std::snprintf(error, error_size, "%s", why.c_str());
    return nullptr;
  };

  if (!host || !rom || !save_dir || !*save_dir || (vulkan && !video))
    return fail("The game could not start.");
  if (rom_size < 4096 || rom_size > 64 * 1024 * 1024)
    return fail("This is not a Nintendo 64 game.");

  {
    std::lock_guard guard(s_open_lock);
    if (s_open)
      return fail("Another Nintendo 64 game is still running.");
    s_open = true;
  }

  auto n64 = std::make_unique<BotoN64>();
  auto game = std::make_shared<Game>();
  n64->game = game;
  const uint8_t* bytes = static_cast<const uint8_t*>(rom);
  game->rom.assign(bytes, bytes + rom_size);
  game->rom.resize((rom_size + 3) & ~size_t(3)); /* the core reads words */
  game->save_dir = save_dir;
  game->host = *host;
  game->has_vulkan = vulkan != nullptr;
  if (vulkan)
  {
    game->vulkan = *vulkan;
    game->video = *video;
  }
  ReadPads(*game);

  s_game = game.get();
  n64->thread = std::thread(GameThread, game);

  /* No time limit: the first start makes all of RT64's shaders. */
  std::unique_lock guard(game->lock);
  game->changed.wait(guard, [&] { return game->started || game->finished; });
  if (!game->finished)
    return n64.release();
  const std::string why = game->error;
  guard.unlock();
  n64->thread.join();
  return fail(why);
}

static bool RunOn(BotoN64* n64, std::unique_lock<std::mutex>& guard)
{
  Game& game = *n64->game;
  if (game.finished || !n64->error.empty())
    return false;

  game.wanted = true;
  game.changed.notify_all();
  if (!game.changed.wait_for(guard, FRAME_LIMIT, [&] { return !game.wanted || game.finished; }))
  {
    n64->error = "The game has stopped responding.";
    n64->hangs = true;
    Log(game, 1, n64->error.c_str());
    return false;
  }
  if (game.finished)
    n64->error = game.error;
  return !game.finished;
}

int boto_n64_run_frame(BotoN64* n64)
{
  Game& game = *n64->game;
  std::unique_lock guard(game.lock);
  ReadPads(game);
  const bool running = RunOn(n64, guard);
  guard.unlock();
  if (!n64->hangs)
    HandOver(game);
  return running;
}

/* To the end of a frame where a state can be saved or loaded. */
static bool RunToWhole(BotoN64* n64, std::unique_lock<std::mutex>& guard)
{
  for (int i = 0; !n64->game->whole; ++i)
  {
    if (i == WHOLE_LIMIT || !RunOn(n64, guard))
      return false;
  }
  return n64->error.empty() && !n64->game->finished;
}

size_t boto_n64_save_state(BotoN64* n64, void* state, size_t size)
{
  Game& game = *n64->game;
  std::unique_lock guard(game.lock);
  if (!RunToWhole(n64, guard))
    return 0;
  const size_t console = boto_core_state_size();
  const size_t needed = sizeof(StateHeader) + console;
  if (!state || size < needed)
    return needed;

  uint8_t* const out = static_cast<uint8_t*>(state) + sizeof(StateHeader);
  RunJob(game, guard, [&] { boto_core_state_save(out); });
  StateHeader header{};
  std::memcpy(header.magic, STATE_MAGIC, sizeof(STATE_MAGIC));
  header.version = STATE_VERSION;
  header.size = console;
  header.hash = XXH3_64bits(out, console);
  std::memcpy(state, &header, sizeof(header));
  return needed;
}

int boto_n64_load_state(BotoN64* n64, const void* state, size_t size)
{
  StateHeader header;
  if (!state || size < sizeof(header))
    return BOTO_N64_STATE_DAMAGED;
  std::memcpy(&header, state, sizeof(header));
  if (std::memcmp(header.magic, STATE_MAGIC, sizeof(STATE_MAGIC)) != 0)
    return BOTO_N64_STATE_DAMAGED;
  if (header.version != STATE_VERSION)
    return BOTO_N64_STATE_OTHER_VERSION;
  const uint8_t* const in = static_cast<const uint8_t*>(state) + sizeof(header);
  if (header.size != size - sizeof(header) || header.hash != XXH3_64bits(in, header.size))
    return BOTO_N64_STATE_DAMAGED;

  Game& game = *n64->game;
  std::unique_lock guard(game.lock);
  if (!RunToWhole(n64, guard))
    return BOTO_N64_STATE_NOT_NOW;
  switch (boto_core_state_check(in, header.size))
  {
  case savestates_memory_good:
    break;
  case savestates_memory_other_version:
    return BOTO_N64_STATE_OTHER_VERSION;
  case savestates_memory_other_game:
    return BOTO_N64_STATE_OTHER_GAME;
  default:
    return BOTO_N64_STATE_DAMAGED;
  }

  std::vector<uint8_t> copy(in, in + header.size);
  RunJob(game, guard, [&] {
    boto_core_state_load(copy.data());
#ifdef BOTO_N64_HAS_VIDEO
    if (game.video_open)
      boto_video_state_loaded();
#endif
  });
  /* What was heard and felt before is not the state's. */
  game.sounds.clear();
  return BOTO_N64_STATE_LOADED;
}

const void* boto_n64_memory(BotoN64*, size_t* size)
{
  return boto_core_memory(size);
}

int boto_n64_reset(BotoN64* n64)
{
  Game& game = *n64->game;
  std::unique_lock guard(game.lock);
  if (!RunToWhole(n64, guard))
    return 0;
  RunJob(game, guard, [] { boto_core_reset(); });
  return 1;
}

int boto_n64_set_cheats(BotoN64* n64, const BotoN64Cheat* cheats, size_t count)
{
  /* No job: the game's thread also waits for its first frame here, and only the core's list changes. */
  Game& game = *n64->game;
  std::lock_guard guard(game.lock);
  if (game.finished || !n64->error.empty())
    return 0;
  /* One that is off stays in the core's list, which is what puts the old values back. */
  for (const std::string& name : game.cheats)
    boto_core_cheat_set(name.c_str(), 0);
  bool good = true;
  for (size_t i = 0; i < count; ++i)
  {
    std::string name = "PLAYER";
    std::vector<m64p_cheat_code> codes;
    for (size_t line = 0; line < cheats[i].count; ++line)
    {
      const BotoN64Code& code = cheats[i].codes[line];
      codes.push_back({code.address, int(code.value & 0xffff)});
      char text[16];
      std::snprintf(text, sizeof(text), " %08X%04X", code.address, code.value & 0xffff);
      name += text;
    }
    if (codes.empty())
      continue;
    if (game.cheats.contains(name))
      boto_core_cheat_set(name.c_str(), 1);
    else if (boto_core_cheat_add(name.c_str(), codes.data(), int(codes.size())))
      game.cheats.insert(name);
    else
      good = false;
  }
  return good;
}

const char* boto_n64_error(const BotoN64* n64)
{
  return n64->error.empty() ? nullptr : n64->error.c_str();
}

double boto_n64_frame_rate(const BotoN64* n64)
{
  return n64->game->frames_per_second;
}

void boto_n64_close(BotoN64* n64)
{
  if (!n64)
    return;
  Game& game = *n64->game;
  std::unique_lock guard(game.lock);
  game.closing = true;
  game.changed.notify_all();
  const auto finished = [&] { return game.finished; };
  bool ended = n64->hangs ? game.finished : game.changed.wait_for(guard, CLOSE_LIMIT, finished);
  if (!ended)
  {
    boto_core_interrupt();
    ended = game.changed.wait_for(guard, CLOSE_LIMIT, finished);
  }
  guard.unlock();
  if (ended)
  {
    n64->thread.join();
  }
  else
  {
    /* It hangs in one instruction. Its thread stays, and no other game can start. */
    std::lock_guard log_guard(game.log_lock);
    game.host = {};
    n64->thread.detach();
  }
  delete n64;
}

int boto_n64_api()
{
  return BOTO_N64_API;
}

}  // extern "C"
