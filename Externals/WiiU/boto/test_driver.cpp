/* Copyright 2026 Boto VR
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Runs games through boto_wiiu.h with no Boto VR around, one after the other in one process. Not
 * installed. Every run prints one line; the exit code is 0 when all ran to the end of their time.
 *
 *   boto-wiiu-test --data DIR --user DIR --cache DIR [options] GAME[:SECONDS] ...
 *   --keep S:PATH       after S seconds the pictures of game N go to PATHN-S_tv.png and PATHN-S_gamepad.png
 *   --film S:T:PATH     every picture of the TV from second S to T, small, in one sheet, PATHN.png
 *   --press S:B:X:Y     from S seconds on, for half a second, the GamePad holds the buttons B (hex) and the
 *                       left stick at X, Y
 *   --touch S:X:Y       from S seconds on, for a quarter of one, the GamePad is touched there (0 to 1)
 *   --turn S:DEG        the GamePad is held upright, facing the TV; from S seconds on it turns DEG degrees to
 *                       the right in a second
 *   --speed S:PERCENT   from S seconds on it runs that fast
 *   --3d S:MODE:LEFT:RIGHT:DISTANCE  from S seconds on, as BotoWiiU3D has them; S 0 for the start. With
 *                       NO_MULTIVIEW=1 in the environment as on a GPU without it
 *   --pause S           after S seconds it is paused for two, which must stop the pictures
 *   --gaze S:ON:U:V[:INNER:MIDDLE]  from S seconds on, foveation around that point of the TV's picture. With
 *                       SHADING_RATE in the environment
 *   --sound PATH        what is heard, as raw 16 bit stereo: PATHN_tv.raw and PATHN_gamepad.raw
 *   --move              the second game's memory cannot lie where the first one's did, as it happens in Boto VR
 *   --pro               a Pro Controller too, which holds what the GamePad holds
 *   --packs TITLE       lists the graphic packs for a title ID, after --data, --user and --cache; no game is needed
 *   --set-pack TITLE ID on|off, or TITLE ID CHOICE=OPTION   switches one
 *   --log               all of Cemu's log
 *   boto-wiiu-test --info GAME ...   says what they are; ICONS=DIR in the environment: with their icons
 *   VALIDATE=1 in the environment: with Vulkan's validation layer */

#ifdef _WIN32
#include <windows.h>

#include <psapi.h>
#include <shellapi.h>
#include <tlhelp32.h>
#else
#include <sys/mman.h>
#include <sys/resource.h>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "boto_wiiu.h"
#include "test_vulkan.h"

namespace
{
using Clock = std::chrono::steady_clock;

struct Event
{
  double at, until;
  uint32_t buttons;
  float x, y;
  bool touch;
};
struct Picture
{
  double at;
  std::string path;
};
std::vector<Event> s_events;
struct Turn
{
  double at;
  float degrees;
};
std::vector<Turn> s_turns;
std::vector<Picture> s_pictures;
double s_film_from = -1.0, s_film_until = 0.0;
std::string s_film;
bool s_log = false;
bool s_pro = false;
bool s_move = false;
std::vector<std::pair<double, int>> s_speeds;  // seconds, percent
std::vector<std::pair<double, BotoWiiU3D>> s_stereo;
std::vector<std::pair<double, BotoWiiUFoveation>> s_foveation;
std::string s_sound;

struct Run
{
  Clock::time_point start = Clock::now();
  std::atomic<uint64_t> frames[2]{}, loud[2]{}, reads{}, rumbles{}, errors{};
  std::ofstream sound[2];
  double Seconds() const { return std::chrono::duration<double>(Clock::now() - start).count(); }
};

#ifdef _WIN32
/* Seconds of all cores so far. */
double CpuTime()
{
  FILETIME created, exited, kernel, user;
  GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user);
  const auto seconds = [](const FILETIME& time) {
    return double(uint64_t{time.dwHighDateTime} << 32 | time.dwLowDateTime) / 1e7;
  };
  return seconds(kernel) + seconds(user);
}
long Threads()
{
  long count = 0;
  const HANDLE all = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
  THREADENTRY32 entry{sizeof(entry)};
  for (BOOL more = Thread32First(all, &entry); more; more = Thread32Next(all, &entry))
    count += entry.th32OwnerProcessID == GetCurrentProcessId();
  CloseHandle(all);
  return count;
}
long Memory()
{
  PROCESS_MEMORY_COUNTERS memory{};
  GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof(memory));
  return long(memory.WorkingSetSize >> 20);
}
void* TakeRoom(size_t size)
{
  return VirtualAlloc(nullptr, size, MEM_RESERVE, PAGE_NOACCESS);
}
void GiveRoom(void* room, size_t)
{
  VirtualFree(room, 0, MEM_RELEASE);
}
#else
/* This process's, from /proc/self/status. */
long Status(const char* name)
{
  std::ifstream file("/proc/self/status");
  for (std::string line; std::getline(file, line);)
  {
    if (line.rfind(name, 0) == 0)
      return std::atol(line.c_str() + std::strlen(name) + 1);
  }
  return 0;
}
long Threads()
{
  return Status("Threads:");
}
long Memory()
{
  return Status("VmRSS:") / 1024;
}
void* TakeRoom(size_t size)
{
  void* const room =
      mmap(nullptr, size, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
  return room == MAP_FAILED ? nullptr : room;
}
void GiveRoom(void* room, size_t size)
{
  munmap(room, size);
}

/* Seconds of all cores so far. */
double CpuTime()
{
  rusage usage{};
  getrusage(RUSAGE_SELF, &usage);
  return double(usage.ru_utime.tv_sec + usage.ru_stime.tv_sec) +
         double(usage.ru_utime.tv_usec + usage.ru_stime.tv_usec) / 1e6;
}
#endif

std::string Seconds(double seconds)
{
  char text[32];
  std::snprintf(text, sizeof(text), "%g", seconds);
  return text;
}

void Log(void* user, int level, const char* text)
{
  if (level == 1)
    ++static_cast<Run*>(user)->errors;
  if (s_log || level == 1)
    std::fprintf(stderr, "  [%d] %s\n", level, text);
}
void Audio(void* user, int screen, const int16_t* stereo, size_t frames)
{
  Run& run = *static_cast<Run*>(user);
  run.frames[screen] += frames;
  if (run.sound[screen].is_open())
    run.sound[screen].write(reinterpret_cast<const char*>(stereo), std::streamsize(frames * 4));
  if (std::any_of(stereo, stereo + frames * 2, [](int16_t s) { return std::abs(s) > 64; }))
    run.loud[screen] += frames;
}
int ReadPad(void* user, int player, BotoWiiUPad* pad)
{
  if (player > (s_pro ? 1 : 0))
    return 0;
  Run& run = *static_cast<Run*>(user);
  ++run.reads;
  const double now = run.Seconds();
  for (const Event& event : s_events)
  {
    if (now < event.at || now >= event.until)
      continue;
    if (event.touch)
    {
      if (player != 0)
        continue;
      pad->touching = 1;
      pad->touch_x = event.x;
      pad->touch_y = event.y;
    }
    else
    {
      pad->buttons |= event.buttons;
      pad->left_x = event.x;
      pad->left_y = event.y;
    }
  }
  if (!s_turns.empty())
  {
    pad->has_motion = 1;
    pad->accel[2] = -1.0f; /* its upper edge is up */
    for (const Turn& turn : s_turns)
    {
      if (now >= turn.at && now < turn.at + 1.0)
        pad->gyro[2] = turn.degrees * 3.14159265f / 180.0f;
    }
  }
  return 1;
}
void Rumble(void* user, int, int on)
{
  static_cast<Run*>(user)->rumbles += on;
}

bool Play(TestVulkan& vulkan, const BotoWiiUFolders& folders, const std::string& path, double seconds,
          double pause_at, int number)
{
  Run run;
  for (int i = 0; i < 2 && !s_sound.empty(); ++i)
    run.sound[i].open(s_sound + std::to_string(number) + (i ? "_gamepad.raw" : "_tv.raw"), std::ios::binary);
  const double cpu = CpuTime();
  const BotoWiiUHost host{&run, Log, Audio, ReadPad, Rumble};
  size_t stereo = 0;
  BotoWiiU3D first_stereo{};
  for (; stereo < s_stereo.size() && s_stereo[stereo].first <= 0.0; ++stereo)
    first_stereo = s_stereo[stereo].second;
  vulkan.Start(first_stereo);
  char error[256] = "";
  BotoWiiU* const wiiu = boto_wiiu_open(&host, vulkan.Vulkan(), vulkan.Video(), &folders, path.c_str(),
                                        error, sizeof(error));
  if (!wiiu)
  {
    std::printf("%d %s: NOT STARTED: %s\n", number, path.c_str(), error);
    return false;
  }
  const double opened = run.Seconds();
  double first = 0.0;
  size_t speed = 0, foveation = 0;
  bool paused = false, pause_worked = true;
  int at_pause = 0, before = 0, filmed = 0;
  double last_second = 0.0;
  std::vector<int> each_second;
  std::vector<Picture> pictures = s_pictures;
  while (run.Seconds() < seconds && boto_wiiu_running(wiiu))
  {
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    const double now = run.Seconds();
    const int count = vulkan.Pictures(BOTO_WIIU_TV);
    if (!first && count)
      first = now;
    if (now - last_second >= 1.0)
    {
      each_second.push_back(count - before);
      before = count;
      last_second = now;
    }
    if (!pictures.empty() && now >= pictures.front().at)
    {
      vulkan.Keep(pictures.front().path + std::to_string(number) + "-" +
                  Seconds(pictures.front().at));
      pictures.erase(pictures.begin());
    }
    if (s_film_from >= 0.0 && filmed == 0 && now >= s_film_from)
    {
      vulkan.Film(s_film + std::to_string(number) + ".png");
      filmed = 1;
    }
    if (filmed == 1 && now >= s_film_until)
    {
      vulkan.Film({});
      filmed = 2;
    }
    for (; speed < s_speeds.size() && now >= s_speeds[speed].first; ++speed)
      boto_wiiu_speed(wiiu, s_speeds[speed].second);
    for (; stereo < s_stereo.size() && now >= s_stereo[stereo].first; ++stereo)
      boto_wiiu_set_3d(wiiu, &s_stereo[stereo].second);
    for (; foveation < s_foveation.size() && now >= s_foveation[foveation].first; ++foveation)
      boto_wiiu_set_foveation(wiiu, &s_foveation[foveation].second);
    if (pause_at > 0.0 && !paused && now >= pause_at)
    {
      paused = true;
      boto_wiiu_pause(wiiu, 1);
      std::this_thread::sleep_for(std::chrono::milliseconds(500));
      at_pause = vulkan.Pictures(BOTO_WIIU_TV);
      std::this_thread::sleep_for(std::chrono::milliseconds(1500));
      pause_worked = vulkan.Pictures(BOTO_WIIU_TV) == at_pause;
      boto_wiiu_pause(wiiu, 0);
    }
  }
  vulkan.Film({});
  const double ran = run.Seconds();
  const double cores = (CpuTime() - cpu) / ran;
  const bool running = boto_wiiu_running(wiiu);
  const char* const why = boto_wiiu_error(wiiu);
  const std::string reason = why ? why : "";
  boto_wiiu_close(wiiu);
  const double closed = run.Seconds() - ran;

  std::printf("%d %s: %.0f s, opened in %.1f, first picture at %.1f, closed in %.2f; pictures TV %d, "
              "GamePad %d; sound TV %.1f s (%.1f loud), GamePad %.1f s (%.1f loud); pad read %llu, rumble %llu; "
              "cores %.1f; threads %ld, memory %ld MB%s%s%s%s\n",
              number, path.substr(path.rfind('/') + 1).c_str(), ran, opened, first, closed,
              vulkan.Pictures(BOTO_WIIU_TV), vulkan.Pictures(BOTO_WIIU_GAMEPAD), run.frames[0] / 48000.0,
              run.loud[0] / 48000.0, run.frames[1] / 48000.0, run.loud[1] / 48000.0,
              (unsigned long long)run.reads, (unsigned long long)run.rumbles, cores, Threads(), Memory(),
              running ? "" : ", ENDED BY ITSELF", reason.empty() ? "" : ": ", reason.c_str(),
              pause_worked ? "" : ", PAUSE DID NOT STOP IT");
  std::printf("  TV pictures each second:");
  for (int count : each_second)
    std::printf(" %d", count);
  std::printf("\n");
  std::fflush(stdout);
  return running && pause_worked;
}
/* --info GAME...: a line for each. 1: one is no game. */
int Info(int count, char** paths)
{
  int bad = 0;
  for (int i = 0; i < count; ++i)
  {
    static BotoWiiUInfo info;
    if (!boto_wiiu_info(paths[i], &info))
    {
      std::printf("NOT A GAME: %s\n", paths[i]);
      bad = 1;
      continue;
    }
    std::printf("%016llx v%u %s %s region %x%s%s: %s (%s)\n", (unsigned long long)info.title_id,
                info.version, info.product_code, info.company_code, info.region,
                info.has_extra_content ? " +extra" : "", info.has_icon ? "" : " NO ICON", info.name,
                info.publisher);
    if (const char* const folder = std::getenv("ICONS"); folder && info.has_icon)
      WritePicture(std::string(folder) + "/" + info.product_code + ".png", BOTO_WIIU_ICON, info.icon);
  }
  return bad;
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
  if (argc > 2 && std::strcmp(argv[1], "--info") == 0)
    return Info(argc - 2, argv + 2);

  BotoWiiUFolders folders{};
  std::vector<std::pair<std::string, double>> games;
  double pause_at = 0.0;
  bool packs = false;
  for (int i = 1; i < argc; ++i)
  {
    const std::string option = argv[i];
    const auto next = [&] {
      if (i + 1 >= argc)
        std::exit((std::fprintf(stderr, "%s needs a value\n", option.c_str()), 2));
      return argv[++i];
    };
    if (option == "--packs" || option == "--set-pack")
    {
      if (!folders.data || !folders.user || !folders.cache)
        return std::fprintf(stderr, "%s goes after --data, --user and --cache\n", option.c_str()), 2;
      packs = true;
      const uint64_t title = std::strtoull(next(), nullptr, 16);
      if (option == "--packs")
      {
        const auto start = std::chrono::steady_clock::now();
        boto_wiiu_packs(&folders, title, nullptr, [](void*, const BotoWiiUPack* pack) {
          std::printf("%s %s | %s | %s\n", pack->on ? "[x]" : "[ ]", pack->id, pack->path, pack->name);
          for (int i = 0; i < pack->choice_count; ++i)
          {
            const BotoWiiUPackChoice& choice = pack->choices[i];
            std::printf("      %s = %s (of %d)\n", choice.name, choice.options[choice.chosen],
                        choice.option_count);
          }
        });
        std::printf("read in %.0f ms\n",
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
        continue;
      }
      const std::string id = next(), change = next();
      const size_t equals = change.find('=');
      const int done = equals == std::string::npos ?
                           boto_wiiu_set_pack(&folders, title, id.c_str(), change == "on", nullptr, nullptr) :
                           boto_wiiu_set_pack(&folders, title, id.c_str(), 0, change.substr(0, equals).c_str(),
                                              change.substr(equals + 1).c_str());
      std::printf("set %s %s: %d\n", id.c_str(), change.c_str(), done);
    }
    else if (option == "--data")
      folders.data = next();
    else if (option == "--user")
      folders.user = next();
    else if (option == "--cache")
      folders.cache = next();
    else if (option == "--log")
      s_log = true;
    else if (option == "--sound")
      s_sound = next();
    else if (option == "--pro")
      s_pro = true;
    else if (option == "--move")
      s_move = true;
    else if (option == "--speed")
    {
      std::pair<double, int> speed;
      const char* const value = next();
      if (std::sscanf(value, "%lf:%d", &speed.first, &speed.second) != 2)
        return std::fprintf(stderr, "%s %s?\n", option.c_str(), value), 2;
      s_speeds.push_back(speed);
    }
    else if (option == "--3d")
    {
      std::pair<double, BotoWiiU3D> at{};
      BotoWiiU3D& to = at.second;
      const char* const value = next();
      if (std::sscanf(value, "%lf:%d:%f:%f:%f", &at.first, &to.mode, &to.shift[0], &to.shift[1], &to.distance) != 5)
        return std::fprintf(stderr, "%s %s?\n", option.c_str(), value), 2;
      s_stereo.push_back(at);
    }
    else if (option == "--gaze")
    {
      std::pair<double, BotoWiiUFoveation> at{0.0, {1, {0.5f, 0.5f}, 0.3f, 0.6f, 1 << 2 | 1, 2 << 2 | 2}};
      BotoWiiUFoveation& to = at.second;
      const char* const value = next();
      if (std::sscanf(value, "%lf:%d:%f:%f:%f:%f", &at.first, &to.on, &to.centre[0], &to.centre[1], &to.inner,
                      &to.middle) < 4)
        return std::fprintf(stderr, "%s %s?\n", option.c_str(), value), 2;
      s_foveation.push_back(at);
    }
    else if (option == "--pause")
      pause_at = std::atof(next());
    else if (option == "--keep")
    {
      const std::string value = next();
      const size_t colon = value.find(':');
      s_pictures.push_back({std::atof(value.c_str()), value.substr(colon + 1)});
    }
    else if (option == "--film")
    {
      const std::string value = next();
      int length = 0;
      if (std::sscanf(value.c_str(), "%lf:%lf:%n", &s_film_from, &s_film_until, &length) != 2 || !length)
        return std::fprintf(stderr, "%s %s?\n", option.c_str(), value.c_str()), 2;
      s_film = value.substr(size_t(length));
    }
    else if (option == "--turn")
    {
      Turn turn{};
      const char* const value = next();
      if (std::sscanf(value, "%lf:%f", &turn.at, &turn.degrees) != 2)
        return std::fprintf(stderr, "%s %s?\n", option.c_str(), value), 2;
      s_turns.push_back(turn);
    }
    else if (option == "--press" || option == "--touch")
    {
      Event event{};
      event.touch = option == "--touch";
      const char* const value = next();
      const int found = event.touch ?
                            std::sscanf(value, "%lf:%f:%f", &event.at, &event.x, &event.y) :
                            std::sscanf(value, "%lf:%x:%f:%f", &event.at, &event.buttons, &event.x, &event.y);
      if (found < 2)
        return std::fprintf(stderr, "%s %s?\n", option.c_str(), value), 2;
      event.until = event.at + (event.touch ? 0.25 : 0.5);
      s_events.push_back(event);
    }
    else
    {
      const size_t colon = option.rfind(':');
      const bool timed = colon != std::string::npos && option.find('/', colon) == std::string::npos;
      games.emplace_back(timed ? option.substr(0, colon) : option,
                         timed ? std::atof(option.c_str() + colon + 1) : 30.0);
    }
  }
  if (!folders.data || !folders.user || !folders.cache || (games.empty() && !packs))
    return std::fprintf(stderr, "See the top of test_driver.cpp\n"), 2;
  if (packs && games.empty())
    std::exit(0);
  std::sort(s_pictures.begin(), s_pictures.end(),
            [](const Picture& a, const Picture& b) { return a.at < b.at; });

  const auto vulkan = TestVulkan::Create();
  if (!vulkan)
    return 2;
  bool good = boto_wiiu_api() == BOTO_WIIU_API;
  int number = 0;
  // Nothing of it is used. Once it is gone there is room above the first game's.
  constexpr size_t ROOM = size_t{64} << 30;
  void* const room = s_move ? TakeRoom(ROOM) : nullptr;
  for (const auto& [path, seconds] : games)
  {
    good &= Play(*vulkan, folders, path, seconds, pause_at, ++number);
    if (number == 1 && room)
      GiveRoom(room, ROOM);
  }
  std::fflush(stdout);
  std::_Exit(good ? 0 : 1); /* as Boto VR: the library stays loaded, with its threads */
}
