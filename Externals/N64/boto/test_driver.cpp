/* Copyright 2026 Boto VR
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Runs games through boto_n64.h with no Boto VR around, one after the other in one process. Not
 * installed. Every run prints one line; the exit code is 0 when all did what was asked.
 *
 *   boto-n64-test [options] ROM[:FRAMES] ...
 *   --saves DIR     one folder per game is made in there (needed)
 *   --wav FILE      the sound of the last game
 *   --pad F:B:X:Y   from frame F on, pad 1 holds buttons B (hex) and the stick at X, Y
 *   --video         with a picture, on a Vulkan device of its own (--stereo: one for each eye,
 *                   --screen: for a screen with depth)
 *   --head X:Y:Z:A  --stereo with the head that many centimetres right, up and back, turned A
 *                   degrees to the left
 *   --keep F:PATH   the picture after frame F of game N goes to PATHN_0.png, PATHN_1.png and
 *                   PATHN_hud.png
 *   --paced         at the console's own speed, with the pictures of each second. EYE_SIZE=N in the
 *                   environment sets the size of an eye of --stereo
 *   --old-gpu       --video, but the device has none of the features RT64 needs
 *   --expect-end    the games have to end by themselves, with a text */

#include <algorithm>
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

namespace
{
struct Press
{
  int frame;
  BotoN64Pad pad;
};

struct Run
{
  std::vector<Press> presses;
  int frame = 0;
  std::thread::id thread;
  bool wrong_thread = false;
  uint32_t rate = 0;
  std::vector<int16_t> sound;
  int rumbles = 0;
};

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
  int count = 0;
  for ([[maybe_unused]] const auto& entry : std::filesystem::directory_iterator("/proc/self/task"))
    ++count;
  return count;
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
  std::vector<std::string> games;
  std::vector<Press> presses;
  std::string saves, wav;
  bool expect_end = false, video = false, old_gpu = false, paced = false;
  int stereo = BOTO_N64_FLAT;
  float head[4] = {};
  std::vector<std::pair<int, std::string>> keep;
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
    else if (arg == "--keep" && more)
    {
      const std::string value = argv[++i];
      const size_t colon = value.find(':');
      if (colon == std::string::npos)
        return 2;
      keep.emplace_back(std::atoi(value.c_str()), value.substr(colon + 1));
    }
    else if (arg == "--pad" && more)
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
      presses.push_back(press);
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
    if (const size_t colon = game.rfind(':'); colon != std::string::npos)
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
      for (const Press& press : r.presses)
        if (press.frame <= r.frame)
          *pad = press.pad;
      return port == 0 ? 1 : 0;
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
      while (run.frame < frames && boto_n64_run_frame(n64))
      {
        ++run.frame;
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
    if (std::filesystem::exists(save_dir))
    {
      for (const auto& entry : std::filesystem::directory_iterator(save_dir))
      {
        std::ifstream save(entry.path(), std::ios::binary);
        const std::string bytes((std::istreambuf_iterator<char>(save)), {});
        std::printf("  %s: %zu bytes, hash %016llx\n", entry.path().filename().c_str(), bytes.size(),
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
