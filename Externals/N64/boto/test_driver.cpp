/* Copyright 2026 Boto VR
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Runs games through boto_n64.h with no Boto VR around, one after the other in one process. Not
 * installed. Every run prints one line; the exit code is 0 when all did what was asked.
 *
 *   boto-n64-test [options] ROM[:FRAMES] ...
 *   --saves DIR     one folder per game is made in there (needed)
 *   --wav FILE      the sound of the last game
 *   --pad F:B:X:Y   from frame F on, pad 1 holds buttons B (hex) and the stick at X, Y (--pad2: pad 2,
 *                   which is only plugged in then)
 *   --video         with a picture, on a Vulkan device of its own (--stereo: one for each eye,
 *                   --screen: for a screen with depth)
 *   --head X:Y:Z:A  --stereo with the head that many centimetres right, up and back, turned A
 *                   degrees to the left
 *   --keep F:PATH   the picture after frame F of game N goes to PATHN_0.png, PATHN_1.png and
 *                   PATHN_hud.png
 *   --paced         at the console's own speed, with the pictures of each second. EYE_SIZE=N in the
 *                   environment sets the size of an eye of --stereo
 *   --state F:N     after frame F a state is saved, the game runs N frames, the state is loaded and the
 *                   game runs those N frames again: they have to be the same. Then twenty saves and
 *                   loads in a row, damaged states, and the frame count goes on from F
 *   --save F:FILE   the state after frame F
 *   --load FILE     the game starts from it, with its frame count at F of --at F
 *   --reset F       the reset button after frame F
 *   --cheat F:CODES from frame F on these cheats are on, and no others: ADDRESS-VALUE in hex, lines of
 *                   one with commas and cheats with slashes between them. Frame 0: from the start
 *   --back F:FILE   after frame F the state in FILE is loaded
 *   --byte F:ADDR   prints the console's byte at ADDR (hex) after frame F
 *   --old-gpu       --video, but the device has none of the features RT64 needs
 *   --expect-end    the games have to end by themselves, with a text */

#ifdef _WIN32
#include <windows.h>

#include <shellapi.h>
#include <tlhelp32.h>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "boto_n64.h"
#include "test_vulkan.h"

/* mupen64plus makes the timing of the console's drives a little random with this. It is part of no state,
 * so --state starts it again with each run of the frames it compares. */
static std::atomic<unsigned> s_random{1};
#ifdef __BIONIC__
#define RAND_THROWS
#else
#define RAND_THROWS noexcept
#endif
extern "C" __attribute__((visibility("default"))) int rand() RAND_THROWS
{
  const unsigned next = s_random.load() * 1103515245u + 12345u;
  s_random = next;
  return (next >> 16) & 0x7fff;
}

namespace
{
struct Press
{
  int frame;
  BotoN64Pad pad;
};

struct Run
{
  std::vector<Press> presses, presses2;
  int frame = 0;
  std::thread::id thread;
  bool wrong_thread = false;
  uint32_t rate = 0;
  std::vector<int16_t> sound;
  int rumbles = 0;
};

std::vector<uint8_t> Save(BotoN64* n64)
{
  std::vector<uint8_t> state(boto_n64_save_state(n64, nullptr, 0));
  if (!state.empty() && boto_n64_save_state(n64, state.data(), state.size()) != state.size())
    state.clear();
  return state;
}

/* All of --state. The game is where it was after it. */
bool TestStates(BotoN64* n64, Run* run, int frames)
{
  const int start = run->frame;
  const std::vector<uint8_t> state = Save(n64);
  if (state.empty())
    return false;
  bool loaded_same = true;
  std::vector<uint8_t> ends[2];
  std::vector<int16_t> sounds[2];
  for (int i = 0; i < 2; ++i)
  {
    s_random = 1;
    const size_t sound = run->sound.size();
    for (int f = 0; f < frames; ++f, ++run->frame)
      if (!boto_n64_run_frame(n64))
        return false;
    ends[i] = Save(n64);
    sounds[i].assign(run->sound.begin() + sound, run->sound.end());
    if (boto_n64_load_state(n64, state.data(), state.size()) != BOTO_N64_STATE_LOADED)
      return false;
    run->frame = start;
    if (const std::vector<uint8_t> again = Save(n64); again != state)
    {
      size_t other = 0;
      for (size_t b = 0; b < std::min(state.size(), again.size()); ++b)
      {
        if (state[b] != again[b] && ++other <= 48)
          std::printf("  byte %zu: %02x or %02x\n", b, state[b], again[b]);
      }
      std::printf("  a state saved right after it was loaded is another one: %zu bytes\n", other);
      loaded_same = false;
    }
  }
  size_t different = 0;
  for (size_t i = 0; i < ends[0].size(); ++i)
  {
    if (ends[0][i] != ends[1][i] && ++different <= 32)
      std::printf("  byte %zu: %02x or %02x\n", i, ends[0][i], ends[1][i]);
  }
  std::printf("  state: %zu bytes, after %d frames twice %zu bytes differ, sound %s (%zu samples)\n",
              state.size(), frames, different, sounds[0] == sounds[1] ? "the same" : "DIFFERS",
              sounds[0].size());

  bool good = loaded_same && different == 0 && sounds[0] == sounds[1];
  for (int i = 0; i < 20; ++i)
  {
    const std::vector<uint8_t> again = Save(n64);
    for (int f = 0; f < 3; ++f)
      good &= boto_n64_run_frame(n64) != 0;
    good &= boto_n64_load_state(n64, again.data(), again.size()) == BOTO_N64_STATE_LOADED;
  }
  const std::vector<uint8_t> before = Save(n64);
  const auto refused = [&](std::vector<uint8_t> bad, size_t size, size_t at, int why) {
    if (at < bad.size())
      bad[at] ^= 0x10;
    return boto_n64_load_state(n64, bad.data(), size) == why;
  };
  good &= refused(state, state.size() / 2, ~size_t(0), BOTO_N64_STATE_DAMAGED);
  good &= refused(state, 10, ~size_t(0), BOTO_N64_STATE_DAMAGED);
  good &= refused(state, state.size(), 0, BOTO_N64_STATE_DAMAGED);
  good &= refused(state, state.size(), 8, BOTO_N64_STATE_OTHER_VERSION);
  good &= refused(state, state.size(), state.size() / 3, BOTO_N64_STATE_DAMAGED);
  good &= refused(state, state.size(), state.size() - 1, BOTO_N64_STATE_DAMAGED);
  good &= before == Save(n64);
  good &= boto_n64_load_state(n64, state.data(), state.size()) == BOTO_N64_STATE_LOADED;
  std::printf("  states %s\n", good ? "good" : "BAD");
  return good;
}

bool SetCheats(BotoN64* n64, const std::string& text)
{
  std::vector<std::vector<BotoN64Code>> lists(1);
  for (size_t at = 0; at < text.size();)
  {
    BotoN64Code code{};
    int length = 0;
    if (std::sscanf(text.c_str() + at, "%8x-%4x%n", &code.address, &code.value, &length) != 2)
      return false;
    lists.back().push_back(code);
    at += length;
    if (at < text.size() && text[at++] == '/')
      lists.emplace_back();
  }
  std::vector<BotoN64Cheat> cheats;
  for (const auto& codes : lists)
    cheats.push_back({codes.data(), codes.size()});
  return boto_n64_set_cheats(n64, cheats.data(), cheats.size()) != 0;
}

uint64_t Hash(const void* data, size_t size, uint64_t hash = 0xcbf29ce484222325ull)
{
  const uint8_t* bytes = static_cast<const uint8_t*>(data);
  for (size_t i = 0; i < size; ++i)
    hash = (hash ^ bytes[i]) * 0x100000001b3ull;
  return hash;
}

int CountThreads()
{
  /* One that was just joined can still be in the list. */
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
#ifdef _WIN32
  int count = 0;
  const HANDLE all = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
  THREADENTRY32 entry{sizeof(entry)};
  for (BOOL more = Thread32First(all, &entry); more; more = Thread32Next(all, &entry))
    count += entry.th32OwnerProcessID == GetCurrentProcessId();
  CloseHandle(all);
  return count;
#else
  int count = 0;
  for ([[maybe_unused]] const auto& entry : std::filesystem::directory_iterator("/proc/self/task"))
    ++count;
  return count;
#endif
}

void WriteWav(const std::string& path, const Run& run)
{
  std::ofstream out(path, std::ios::binary);
  const auto word = [&](uint32_t value, int size) {
    out.write(reinterpret_cast<const char*>(&value), size);
  };
  const uint32_t size = uint32_t(run.sound.size() * 2);
  out.write("RIFF", 4);
  word(36 + size, 4);
  out.write("WAVEfmt ", 8);
  word(16, 4);
  word(1, 2);
  word(2, 2);
  word(run.rate, 4);
  word(run.rate * 4, 4);
  word(4, 2);
  word(16, 2);
  out.write("data", 4);
  word(size, 4);
  out.write(reinterpret_cast<const char*>(run.sound.data()), size);
}
}  // namespace

int main(int argc, char** argv)
{
#ifdef _WIN32
  /* In UTF-8, as Boto VR has them. */
  std::vector<std::string> arguments;
  std::vector<char*> pointers;
  wchar_t** const wide = CommandLineToArgvW(GetCommandLineW(), &argc);
  for (int i = 0; i < argc; ++i)
  {
    char text[4096];
    WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, text, sizeof(text), nullptr, nullptr);
    arguments.emplace_back(text);
  }
  for (std::string& argument : arguments)
    pointers.push_back(argument.data());
  argv = pointers.data();
#endif
  std::vector<std::string> games;
  std::vector<Press> presses, presses2;
  std::string saves, wav;
  bool expect_end = false, video = false, old_gpu = false, paced = false;
  int stereo = BOTO_N64_FLAT;
  float head[4] = {};
  std::vector<std::pair<int, std::string>> keep, save_state;
  std::string load_state;
  std::vector<std::pair<int, std::string>> cheats, back, bytes;
  int load_at = 0, state_frame = -1, state_frames = 0, reset = -1;
  for (int i = 1; i < argc; ++i)
  {
    const std::string arg = argv[i];
    const bool more = i + 1 < argc;
    if (arg == "--saves" && more)
      saves = argv[++i];
    else if (arg == "--wav" && more)
      wav = argv[++i];
    else if (arg == "--expect-end")
      expect_end = true;
    else if (arg == "--paced")
      paced = true;
    else if (arg == "--video")
      video = true;
    else if (arg == "--old-gpu")
      video = old_gpu = true;
    else if (arg == "--stereo")
    {
      video = true;
      stereo = BOTO_N64_EYES;
    }
    else if (arg == "--screen")
    {
      video = true;
      stereo = BOTO_N64_SCREEN;
    }
    else if (arg == "--head" && more)
    {
      if (std::sscanf(argv[++i], "%f:%f:%f:%f", &head[0], &head[1], &head[2], &head[3]) != 4)
        return 2;
    }
    else if (arg == "--state" && more)
    {
      if (std::sscanf(argv[++i], "%d:%d", &state_frame, &state_frames) != 2)
        return 2;
    }
    else if (arg == "--load" && more)
      load_state = argv[++i];
    else if (arg == "--at" && more)
      load_at = std::atoi(argv[++i]);
    else if (arg == "--reset" && more)
      reset = std::atoi(argv[++i]);
    else if ((arg == "--save" || arg == "--cheat" || arg == "--back" || arg == "--byte") && more)
    {
      const std::string value = argv[++i];
      const size_t colon = value.find(':');
      if (colon == std::string::npos)
        return 2;
      auto& list = arg == "--save" ? save_state : arg == "--cheat" ? cheats : arg == "--back" ? back : bytes;
      list.emplace_back(std::atoi(value.c_str()), value.substr(colon + 1));
    }
    else if (arg == "--keep" && more)
    {
      const std::string value = argv[++i];
      const size_t colon = value.find(':');
      if (colon == std::string::npos)
        return 2;
      keep.emplace_back(std::atoi(value.c_str()), value.substr(colon + 1));
    }
    else if ((arg == "--pad" || arg == "--pad2") && more)
    {
      int frame = 0, x = 0, y = 0;
      unsigned buttons = 0;
      if (std::sscanf(argv[++i], "%d:%x:%d:%d", &frame, &buttons, &x, &y) < 2)
        return 2;
      Press press{};
      press.frame = frame;
      press.pad.buttons = decltype(press.pad.buttons)(buttons);
      press.pad.stick_x = decltype(press.pad.stick_x)(x);
      press.pad.stick_y = decltype(press.pad.stick_y)(y);
      (arg == "--pad" ? presses : presses2).push_back(press);
    }
    else if (arg.rfind("--", 0) == 0)
      return 2;
    else
      games.push_back(arg);
  }
  if (saves.empty() || games.empty())
  {
    std::fprintf(stderr, "boto-n64-test --saves DIR ROM[:FRAMES] ...\n");
    return 2;
  }

  std::unique_ptr<TestVulkan> vulkan;
  if (video && !(vulkan = TestVulkan::Create(stereo, head)))
    return 1;

  bool good = true;
  /* The first game may leave threads of the Vulkan driver. */
  int threads_before = CountThreads();
  for (const std::string& game : games)
  {
    std::string path = game;
    int frames = 600;
    if (const size_t colon = game.rfind(':');
        colon != std::string::npos && game.find_first_not_of("0123456789", colon + 1) == std::string::npos)
    {
      path = game.substr(0, colon);
      frames = std::atoi(game.c_str() + colon + 1);
    }
    std::ifstream file(path, std::ios::binary);
    const std::vector<char> rom((std::istreambuf_iterator<char>(file)), {});
    const std::string name = std::filesystem::path(path).stem().string();
    const std::string save_dir = saves + "/" + name;

    Run run;
    run.presses = presses;
    run.presses2 = presses2;
    run.thread = std::this_thread::get_id();
    BotoN64Host host{};
    host.user = &run;
    host.log = [](void*, int level, const char* text) {
      std::fprintf(stderr, "  [%d] %s\n", level, text);
    };
    host.audio = [](void* user, const int16_t* samples, size_t count, uint32_t rate) {
      Run& r = *static_cast<Run*>(user);
      r.wrong_thread |= r.thread != std::this_thread::get_id();
      r.rate = rate;
      r.sound.insert(r.sound.end(), samples, samples + count * 2);
    };
    host.read_pad = [](void* user, int port, BotoN64Pad* pad) {
      Run& r = *static_cast<Run*>(user);
      r.wrong_thread |= r.thread != std::this_thread::get_id();
      if (port > 1 || (port == 1 && r.presses2.empty()))
        return 0;
      for (const Press& press : port == 0 ? r.presses : r.presses2)
        if (press.frame <= r.frame)
          *pad = press.pad;
      return 1;
    };
    host.rumble = [](void* user, int, int on) {
      Run& r = *static_cast<Run*>(user);
      r.wrong_thread |= r.thread != std::this_thread::get_id();
      r.rumbles += on != 0;
    };

    char error[512] = "";
    if (vulkan)
      vulkan->Start();
    BotoN64Vulkan device{};
    if (vulkan)
      device = *vulkan->Vulkan();
    if (old_gpu)
      device.features = nullptr;
    BotoN64* n64 = boto_n64_open(&host, vulkan ? &device : nullptr,
                                 vulkan ? vulkan->Video() : nullptr, rom.data(), rom.size(), save_dir.c_str(),
                                 error, sizeof(error));
    std::string why = error;
    double rate = 0;
    if (n64)
    {
      rate = boto_n64_frame_rate(n64);
      const auto begin = std::chrono::steady_clock::now();
      int seen = 0;
      if (!load_state.empty())
      {
        std::ifstream in(load_state, std::ios::binary);
        const std::vector<char> state((std::istreambuf_iterator<char>(in)), {});
        const int result = boto_n64_load_state(n64, state.data(), state.size());
        std::printf("  loading %s: %d\n", load_state.c_str(), result);
        if (result == BOTO_N64_STATE_LOADED)
          run.frame = load_at;
      }
      const auto step = [&] {
        for (const auto& [frame, path] : back)
        {
          if (frame != run.frame)
            continue;
          std::ifstream in(path, std::ios::binary);
          const std::vector<char> state((std::istreambuf_iterator<char>(in)), {});
          std::printf("  frame %d: loading %s: %d\n", frame, path.c_str(),
                      boto_n64_load_state(n64, state.data(), state.size()));
        }
        for (const auto& [frame, text] : bytes)
        {
          size_t size = 0;
          const auto* const memory = static_cast<const uint8_t*>(boto_n64_memory(n64, &size));
          const size_t at = std::strtoul(text.c_str(), nullptr, 16);
          if (frame == run.frame && at < size)
            std::printf("  frame %d: %06zx is %02x\n", frame, at, memory[at ^ 3]);
        }
        for (const auto& [frame, text] : cheats)
        {
          if (frame == run.frame)
            good &= SetCheats(n64, text);
        }
      };
      step();
      while (run.frame < frames && boto_n64_run_frame(n64))
      {
        ++run.frame;
        step();
        if (paced)
        {
          std::this_thread::sleep_until(
              begin + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                          std::chrono::duration<double>(run.frame / rate)));
          if (vulkan && run.frame % int(rate + 0.5) == 0)
            std::printf(" %d", vulkan->Pictures() - std::exchange(seen, vulkan->Pictures()));
        }
        for (const auto& [frame, picture] : keep)
          if (vulkan && frame == run.frame)
            vulkan->Keep(picture + std::to_string(&game - games.data()));
        if (run.frame == reset)
          std::printf("  reset: %d\n", boto_n64_reset(n64));
        for (const auto& [frame, path] : save_state)
        {
          if (frame != run.frame)
            continue;
          const std::vector<uint8_t> state = Save(n64);
          std::ofstream(path, std::ios::binary)
              .write(reinterpret_cast<const char*>(state.data()), state.size());
        }
        if (run.frame == std::exchange(state_frame, run.frame == state_frame ? -1 : state_frame))
          good &= TestStates(n64, &run, state_frames);
      }
      why = boto_n64_error(n64) ? boto_n64_error(n64) : "";
      boto_n64_close(n64);
    }

    int64_t loudest = 0;
    for (const int16_t sample : run.sound)
      loudest = std::max<int64_t>(loudest, std::abs(int(sample)));
    std::printf("%s: %d frames at %.0f Hz, sound %zu frames at %u Hz, loudest %d, hash %016llx, "
                "rumble %d, threads left %d%s%s%s\n",
                name.c_str(), run.frame, rate, run.sound.size() / 2, run.rate, int(loudest),
                (unsigned long long)Hash(run.sound.data(), run.sound.size() * 2), run.rumbles,
                CountThreads() - threads_before, why.empty() ? "" : ", ended: ", why.c_str(),
                run.wrong_thread ? ", CALLED ON ANOTHER THREAD" : "");
    const std::filesystem::path save_path(reinterpret_cast<const char8_t*>(save_dir.c_str()));
    if (std::filesystem::exists(save_path))
    {
      for (const auto& entry : std::filesystem::directory_iterator(save_path))
      {
        std::ifstream save(entry.path(), std::ios::binary);
        const std::string bytes((std::istreambuf_iterator<char>(save)), {});
        std::printf("  %s: %zu bytes, hash %016llx\n", entry.path().filename().string().c_str(), bytes.size(),
                    (unsigned long long)Hash(bytes.data(), bytes.size()));
      }
    }
    if (vulkan)
      std::printf("  %d pictures\n", vulkan->Pictures());
    std::fflush(stdout);
    if (vulkan && &game == &games.front())
      threads_before = CountThreads();
    good &= !run.wrong_thread && CountThreads() == threads_before;
    good &= expect_end ? !why.empty() : why.empty() && run.frame == frames;
    if (!wav.empty())
      WriteWav(wav, run);
  }
  return good ? 0 : 1;
}
