/* Copyright 2026 Boto VR
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Cemu without its program: what main.cpp, the user interface and the Android app do there to start it,
 * to run one game after another, and for its windows, sound and controllers. */

#include "boto_wiiu.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>

#include <boost/algorithm/string/predicate.hpp>

#include "Cafe/CafeSystem.h"
#include "Cafe/GraphicPack/GraphicPack2.h"
#include "Cafe/HW/Latte/Core/Latte.h"
#include "Cafe/HW/Latte/Core/LatteOverlay.h"
#include "Cafe/HW/Latte/Core/LatteView.h"
#include "Cafe/HW/Latte/Renderer/Vulkan/VulkanAPI.h"
#include "Cafe/HW/Latte/Renderer/Vulkan/VulkanRenderer.h"
#include "Cafe/OS/libs/snd_core/ax.h"
#include "Cafe/TitleList/SaveList.h"
#include "Cafe/TitleList/TitleInfo.h"
#include "Cafe/TitleList/TitleList.h"
#include "Cemu/Logging/CemuLogging.h"
#include "Cemu/ncrypto/ncrypto.h"
#include "Common/socket.h"
#include "WindowSystem.h"
#include "audio/IAudioAPI.h"
#include "audio/IAudioInputAPI.h"
#include "config/ActiveSettings.h"
#include "config/CemuConfig.h"
#include "config/NetworkSettings.h"
#include "host.h"
#include "input/InputManager.h"
#include "input/api/Controller.h"
#include "input/emulated/ProController.h"
#include "input/emulated/VPADController.h"
#include "input/motion/MotionHandler.h"
#include "util/crypto/aes128.h"
#include "vulkan_host.h"

/* main.cpp's. */
std::atomic_bool g_isGPUInitFinished = false;

struct BotoWiiU
{
  BotoWiiUHost host;
  std::atomic_bool running{true};
  std::mutex error_lock;
  std::string error;
};

namespace
{
/* Around everything that starts or stops a game: a game can do both by itself, on a thread of its own. */
std::mutex s_life;
BotoWiiU* s_game = nullptr;

void SetError(BotoWiiU* game, std::string_view text)
{
  std::lock_guard guard(game->error_lock);
  if (game->error.empty())
    game->error = text;
}

/* The log. Cemu keeps one of its own too, log.txt in the user folder. */

class LogTarget final : public LoggingCallbacks
{
public:
  void Log(std::string_view, std::string_view text) override { Send(3, text); }
  void Log(std::string_view filter, std::wstring_view text) override
  {
    Log(filter, boost::nowide::narrow(std::wstring(text)));
  }
  /* Threads of the library go on without a game: once this returns, none of them uses the last one. */
  void SetTarget(const BotoWiiU* game)
  {
    std::lock_guard guard(m_lock);
    m_target = game;
  }
  void Send(int level, std::string_view text)
  {
    std::lock_guard guard(m_lock);
    if (m_target)
      m_target->host.log(m_target->host.user, level, std::string(text).c_str());
  }

private:
  std::mutex m_lock;
  const BotoWiiU* m_target = nullptr;
};
LogTarget s_log;

/* Sound */

class Sound final : public IAudioAPI
{
public:
  Sound(const BotoWiiUHost& host, int screen)
      : IAudioAPI(48000, 2, FRAMES, 16), m_host(host), m_screen(screen)
  {
  }
  AudioAPI GetType() const override { return Cubeb; }
  /* The console's own clock makes the pace, Boto's mixer takes up what is left. */
  bool NeedAdditionalBlocks() const override { return false; }
  bool FeedBlock(sint16* data) override
  {
    m_host.audio(m_host.user, m_screen, data, FRAMES);
    return true;
  }
  bool Play() override { return true; }
  bool Stop() override { return true; }

private:
  static constexpr uint32 FRAMES = snd_core::AX_SAMPLES_PER_3MS_48KHZ * 4; /* AX_FRAMES_PER_GROUP */
  const BotoWiiUHost m_host;
  const int m_screen;
};

/* A game that ends takes them with it. */
void MakeSound(const BotoWiiUHost& host)
{
  std::unique_lock guard(g_audioMutex);
  g_tvAudio = std::make_unique<Sound>(host, BOTO_WIIU_TV);
  g_padAudio = std::make_unique<Sound>(host, BOTO_WIIU_GAMEPAD);
}

/* Controllers */

class Pad final : public ControllerBase
{
public:
  Pad(const BotoWiiUHost& host, int player)
      : ControllerBase(fmt::format("boto{}", player), "Boto VR"), m_host(host), m_player(player)
  {
    /* Nothing is held as far as this is concerned: Cemu would take what is held right now as the
     * controller's rest position. */
    m_is_calibrated = true;
    Settings settings;
    settings.axis.deadzone = settings.rotation.deadzone = settings.trigger.deadzone = 0.0f; /* Boto's */
    settings.motion = true;
    set_settings(settings);
  }

  std::string_view api_name() const override { return "Boto"; }
  InputAPI::Type api() const override { return InputAPI::Device; }
  bool is_connected() override { return true; }

  ControllerState raw_state() override
  {
    BotoWiiUPad pad{};
    if (!m_host.read_pad(m_host.user, m_player, &pad))
      pad = {};
    const auto now = std::chrono::steady_clock::now();
    ControllerState state{};
    std::lock_guard guard(m_lock);
    if (pad.has_motion)
    {
      const float seconds = std::chrono::duration<float>(now - m_motion_time).count();
      if (m_pad.has_motion && seconds > 0.0f)
      {
        /* The signs are those of Cemu's SDL controllers. */
        m_motion.processMotionSample(std::min(seconds, 1.0f), pad.gyro[0], -pad.gyro[1], -pad.gyro[2],
                                     -pad.accel[0], pad.accel[1], pad.accel[2]);
      }
      m_motion_time = now;
    }
    m_previous_touch = m_pad.touching ? glm::vec2{m_pad.touch_x, m_pad.touch_y} :
                                        glm::vec2{pad.touch_x, pad.touch_y};
    m_pad = pad;
    for (uint32 bit = 0; bit < 32; ++bit)
    {
      if (pad.buttons & (1u << bit))
        state.buttons.SetButtonState(kButton0 + bit, true);
    }
    state.axis = {pad.left_x, pad.left_y};
    state.rotation = {pad.right_x, pad.right_y};
    return state;
  }

  bool has_position() override
  {
    std::lock_guard guard(m_lock);
    return m_pad.touching != 0;
  }
  glm::vec2 get_position() override
  {
    std::lock_guard guard(m_lock);
    return glm::clamp(glm::vec2{m_pad.touch_x, m_pad.touch_y}, 0.0f, 1.0f);
  }
  glm::vec2 get_prev_position() override
  {
    std::lock_guard guard(m_lock);
    return m_previous_touch;
  }
  PositionVisibility GetPositionVisibility() override
  {
    return has_position() ? PositionVisibility::FULL : PositionVisibility::NONE;
  }

  bool has_motion() override
  {
    std::lock_guard guard(m_lock);
    return m_pad.has_motion != 0;
  }
  MotionSample get_motion_sample() override
  {
    std::lock_guard guard(m_lock);
    return m_motion.getMotionSample();
  }

  bool has_rumble() override { return true; }
  void start_rumble() override { Rumble(true); }
  void stop_rumble() override { Rumble(false); }

private:
  void Rumble(bool on)
  {
    if (m_rumble.exchange(on) != on)
      m_host.rumble(m_host.user, m_player, on);
  }

  const BotoWiiUHost m_host;
  const int m_player;
  std::atomic_bool m_rumble{false};
  std::mutex m_lock;
  BotoWiiUPad m_pad{};
  glm::vec2 m_previous_touch{};
  WiiUMotionHandler m_motion;
  std::chrono::steady_clock::time_point m_motion_time{};
};

/* Both kinds have the same names for theirs. */
template <typename T>
void Map(EmulatedController& to, const std::shared_ptr<ControllerBase>& from)
{
  constexpr uint32 buttons[] = {
      T::kButtonId_A,    T::kButtonId_B,     T::kButtonId_X,    T::kButtonId_Y,    T::kButtonId_L,
      T::kButtonId_R,    T::kButtonId_ZL,    T::kButtonId_ZR,   T::kButtonId_Plus, T::kButtonId_Minus,
      T::kButtonId_Home, T::kButtonId_Up,    T::kButtonId_Down, T::kButtonId_Left, T::kButtonId_Right,
      T::kButtonId_StickL, T::kButtonId_StickR}; /* in the order of BOTO_WIIU_A and so on */
  for (size_t i = 0; i < std::size(buttons); ++i)
    to.set_mapping(buttons[i], from, kButton0 + i);
  to.set_mapping(T::kButtonId_StickL_Up, from, kAxisYP);
  to.set_mapping(T::kButtonId_StickL_Down, from, kAxisYN);
  to.set_mapping(T::kButtonId_StickL_Left, from, kAxisXN);
  to.set_mapping(T::kButtonId_StickL_Right, from, kAxisXP);
  to.set_mapping(T::kButtonId_StickR_Up, from, kRotationYP);
  to.set_mapping(T::kButtonId_StickR_Down, from, kRotationYN);
  to.set_mapping(T::kButtonId_StickR_Left, from, kRotationXN);
  to.set_mapping(T::kButtonId_StickR_Right, from, kRotationXP);
}

void MakePads(const BotoWiiUHost& host)
{
  InputManager& manager = InputManager::instance();
  for (int player = 0; player < BOTO_WIIU_PLAYERS; ++player)
  {
    manager.delete_controller(player);
    BotoWiiUPad ignored{};
    if (player != 0 && !host.read_pad(host.user, player, &ignored))
      continue; /* a game shows one more player for each that is there */
    const auto pad = std::make_shared<Pad>(host, player);
    const auto type = player == 0 ? EmulatedController::VPAD : EmulatedController::Pro;
    const auto emulated = manager.set_controller(player, type, pad);
    if (!emulated)
      continue;
    if (player == 0)
      Map<VPADController>(*emulated, pad);
    else
      Map<ProController>(*emulated, pad);
  }
}

void DropPads()
{
  for (int player = 0; player < BOTO_WIIU_PLAYERS; ++player)
    InputManager::instance().delete_controller(player);
}

/* The console */

class Console final : public CafeSystem::SystemImplementation
{
public:
  void CafeRecreateCanvas() override {} /* Start does it */
  void CafePPCProcessExit() override {} /* BotoHost::TitleExited */
} s_console;

/* The system files a game may read, as Cemu's user interface makes them. */
void MakeFolders()
{
  const fs::path mlc = ActiveSettings::GetMlcPath();
  for (const char* folder : {"sys", "usr/title/00050000", "usr/title/0005000c", "usr/title/0005000e",
                             "usr/save/00050010/1004a000/user/common/db",
                             "usr/save/00050010/1004a100/user/common/db",
                             "usr/save/00050010/1004a200/user/common/db"})
    fs::create_directories(mlc / folder);
  const fs::path languages = mlc / "sys/title/0005001b/1005c000/content";
  fs::create_directories(languages);
  if (!fs::exists(languages / "language.txt"))
  {
    std::ofstream file(languages / "language.txt");
    for (const char* language : {"ja", "en", "fr", "de", "it", "es", "ko", "nl", "pt", "ru", "zh"})
      file << '"' << language << "\",\n";
  }
  if (!fs::exists(languages / "country.txt"))
  {
    std::ofstream file(languages / "country.txt");
    for (int i = 0; i < 201; ++i)
    {
      const std::string country = NCrypto::GetCountryAsString(i);
      file << (boost::iequals(country, "NN") ? "NULL,\n" : '"' + country + "\",\n");
    }
  }
}

/* Around Cemu's settings: the packs are read and switched while a game runs. */
std::mutex s_settings;

/* The folders and Cemu's settings: all that the packs need. */
void InitFolders(const BotoWiiUFolders& folders)
{
  static bool done = false;
  std::lock_guard guard(s_settings);
  if (done)
    return;

  std::set<fs::path> not_writable;
  const fs::path data = _utf8ToPath(folders.data), user = _utf8ToPath(folders.user),
                 cache = _utf8ToPath(folders.cache);
  ActiveSettings::SetPaths(false, data / "boto-wiiu", user, user, cache, data, not_writable);
  if (!not_writable.empty())
    throw std::runtime_error("Can't write to " + _pathToUtf8(*not_writable.begin()));
  GetConfigHandle().SetFilename(ActiveSettings::GetConfigPath("settings.xml").generic_wstring());
  GetConfigHandle().Load();
  done = true;
}

void InitCemu();

void InitOnce(const BotoWiiUFolders& folders)
{
  InitFolders(folders);
  /* Cemu can't do this twice, not even after half of it. */
  static bool started = false;
  static std::string failure = "The Wii U library did not start.";
  if (started)
  {
    if (!failure.empty())
      throw std::runtime_error(failure);
    return;
  }
  started = true;
  try
  {
    InitCemu();
    failure.clear();
  }
  catch (const std::exception& ex)
  {
    failure = ex.what();
    throw;
  }
}

void InitCemu()
{
  MakeFolders();
  NetworkConfig::LoadOnce();
  ActiveSettings::Init();
  LatteOverlay_init();

#if BOOST_OS_WINDOWS
  WSADATA sockets;
  WSAStartup(MAKEWORD(2, 2), &sockets);
#endif
  /* CemuCommonInit, without the crash handler: the process is Boto's. */
  AES128_init();
  PPCTimer_init();
  CemuConfig& config = GetConfig();
  config.graphic_api = kVulkan;
  config.vsync = 0; /* the picture goes to Boto's screens, which have a pace of their own */
  config.vk_graphic_device_uuid = {};
  config.tv_volume = config.pad_volume = 100; /* Boto's to change */
  config.notification.position = ScreenPosition::kDisabled;
  config.overlay.position = ScreenPosition::kDisabled;
  IAudioAPI::InitializeStatic();
  IAudioInputAPI::InitializeStatic();
  CafeSystem::Initialize();
  CafeSystem::SetImplementation(&s_console);
  CafeTitleList::Initialize(ActiveSettings::GetUserDataPath("title_list_cache.xml"));
  CafeTitleList::SetMLCPath(ActiveSettings::GetMlcPath());
  CafeSaveList::Initialize();
  CafeSaveList::SetMLCPath(ActiveSettings::GetMlcPath());
  CafeSaveList::Refresh();
}

/* The renderer goes with each game. */
void MakeRenderer()
{
  InitializeGlobalVulkan();
  g_renderer = std::make_unique<VulkanRenderer>();
  const WindowSystem::WindowInfo& window = WindowSystem::GetWindowInfo();
  VulkanRenderer::GetInstance()->InitializeSurface({window.phys_width, window.phys_height}, true);
  VulkanRenderer::GetInstance()->InitializeSurface({window.phys_pad_width, window.phys_pad_height},
                                                   false);
}

void ReadPacks(TitleId title_id)
{
  std::lock_guard guard(s_settings);
  GraphicPack2::SetGraphicPacks(GraphicPack2::ReadFor(title_id));
}

/* The packs come first: one can ask for more memory, and that is made here. */
void Prepare(TitleId title_id, const char* failure)
{
  ReadPacks(title_id);
  if (CafeSystem::PrepareForegroundTitle(title_id) != CafeSystem::PREPARE_STATUS_CODE::SUCCESS)
    throw std::runtime_error(failure);
}

/* The title is mounted already. */
void Start(const BotoWiiU& game)
{
  MakeRenderer();
  MakeSound(game.host);
  g_isGPUInitFinished = false; /* only ever set by Cemu, which would not wait the second time */
  CafeSystem::LaunchForegroundTitle();
}

/* The other way round. */
void End()
{
  CafeSystem::ResumeTitle(); /* its threads have to see that they are to end */
  CafeSystem::ShutdownTitle();
  Latte_DropRenderer();
}

/* What a game that didn't get as far as running leaves. */
void Abandon()
{
  CafeSystem::AbandonTitle();
  Latte_DropRenderer();
}

void Mount(const fs::path& path)
{
  TitleInfo title{path};
  if (!title.IsValid())
  {
    const CafeTitleFileType type = DetermineCafeSystemFileType(path);
    if (type == CafeTitleFileType::RPX || type == CafeTitleFileType::ELF)
    {
      if (CafeSystem::PrepareForegroundTitleFromStandaloneRPX(path) !=
          CafeSystem::PREPARE_STATUS_CODE::SUCCESS)
        throw std::runtime_error("This program can't be started.");
      ReadPacks(CafeSystem::GetForegroundTitleId());
      return;
    }
    switch (title.GetInvalidReason())
    {
    case TitleInfo::InvalidReason::NO_DISC_KEY:
      throw std::runtime_error("The key of this disc image is missing.");
    case TitleInfo::InvalidReason::NO_TITLE_TIK:
      throw std::runtime_error("The ticket (title.tik) of this game is missing.");
    default:
      throw std::runtime_error("This is not a Wii U game, or it is damaged.");
    }
  }
  /* The list starts over with what is installed: an update may be new, or gone, and another copy of this
   * game that ran before would win over this one with a higher version. */
  CafeTitleList::Refresh();
  while (CafeTitleList::IsScanning())
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  CafeTitleList::AddTitleFromPath(path);
  TitleId base;
  if (!CafeTitleList::FindBaseTitleId(title.GetAppTitleId(), base))
    throw std::runtime_error("This is an update or extra content. Its game is missing.");
  Prepare(base, "The game's files can't be read.");
}
}  // namespace

/* What Cemu's own files call */

void BotoHost::Failed(const char* why)
{
  if (BotoWiiU* const game = s_game)
  {
    SetError(game, why);
    game->running = false;
  }
}

void BotoHost::GameFailed(const char* why)
{
  /* Caught where the thread that starts the game begins; the rest goes in boto_wiiu_close. */
  throw std::runtime_error(why);
}

void BotoHost::RelaunchTitle(uint64_t title_id)
{
  std::lock_guard guard(s_life);
  if (!s_game || !CafeSystem::IsTitleRunning())
    return; /* closed in the meantime */
  const bool paused = CafeSystem::IsTitlePaused();
  End();
  try
  {
    Prepare(title_id, "The game asked for another one, which isn't there.");
    Start(*s_game);
    if (paused)
      CafeSystem::PauseTitle();
  }
  catch (const std::exception& ex)
  {
    Abandon();
    SetError(s_game, ex.what());
    s_game->running = false;
  }
}

void BotoHost::TitleExited(int32_t status)
{
  std::lock_guard guard(s_life);
  if (!s_game || !CafeSystem::IsTitleRunning())
    return;
  End();
  if (status != 0)
    SetError(s_game, fmt::format("The game ended with error {}.", status));
  s_game->running = false;
}

/* The interface */

void boto_wiiu_packs(const BotoWiiUFolders* folders, uint64_t title_id, void* user,
                     void (*pack)(void* user, const BotoWiiUPack* pack))
try
{
  InitFolders(*folders);
  std::unique_lock guard(s_settings);
  const auto packs = GraphicPack2::ReadFor(title_id);
  guard.unlock();
  for (const auto& gp : packs)
  {
    if (!gp->IsForRenderer(RendererAPI::Vulkan))
      continue;
    std::vector<std::string> order;
    const auto presets = gp->GetCategorizedPresets(order);
    std::deque<std::vector<const char*>> options;
    std::vector<BotoWiiUPackChoice> choices;
    for (const std::string& category : order)
    {
      std::vector<const char*>& names = options.emplace_back();
      int chosen = 0;
      for (const auto& preset : presets.at(category))
      {
        if (!preset->visible)
          continue;
        if (preset->active)
          chosen = static_cast<int>(names.size());
        names.push_back(preset->name.c_str());
      }
      if (!names.empty())
        choices.push_back({category.c_str(), names.data(), static_cast<int>(names.size()), chosen});
    }
    const std::string id = gp->GetNormalizedPathString();
    const BotoWiiUPack found{id.c_str(),
                             gp->GetVirtualPath().c_str(),
                             gp->GetName().c_str(),
                             gp->GetDescription().c_str(),
                             gp->IsEnabled(),
                             choices.data(),
                             static_cast<int>(choices.size())};
    pack(user, &found);
  }
}
catch (const std::exception& ex)
{
  cemuLog_log(LogType::Force, "The graphic packs can't be read: {}", ex.what());
}

int boto_wiiu_set_pack(const BotoWiiUFolders* folders, uint64_t title_id, const char* id, int on,
                       const char* choice, const char* option)
try
{
  InitFolders(*folders);
  std::lock_guard guard(s_settings);
  const auto packs = GraphicPack2::ReadFor(title_id);
  const auto found = std::ranges::find_if(
      packs, [id](const auto& gp) { return gp->GetNormalizedPathString() == id; });
  if (found == packs.end())
    return 0;
  GraphicPack2& gp = **found;
  if (!choice)
    gp.SetEnabled(on != 0);
  else if (!gp.SetActivePreset(choice, option))
    return 0;

  /* As Cemu's own window saves them. */
  auto& entries = GetConfig().graphic_pack_entries;
  const fs::path key = _utf8ToPath(id);
  entries.erase(key);
  if (gp.IsEnabled())
  {
    auto& entry = entries[key];
    for (const auto& preset : gp.GetActivePresets())
      entry.try_emplace(preset->category, preset->name);
  }
  else if (gp.IsDefaultEnabled())
  {
    entries[key].try_emplace("_disabled", "false");
  }
  GetConfigHandle().Save();
  return 1;
}
catch (const std::exception& ex)
{
  cemuLog_log(LogType::Force, "The graphic pack can't be changed: {}", ex.what());
  return 0;
}

static LatteViewScreen ViewScreen(const BotoWiiU3D& stereo)
{
  const auto mode = stereo.mode == BOTO_WIIU_3D_GEOMETRY ? LatteViewMode::Geometry :
                    stereo.mode == BOTO_WIIU_3D_DEPTH    ? LatteViewMode::Depth :
                                                           LatteViewMode::Off;
  return {mode, {stereo.shift[0], stereo.shift[1]}, stereo.distance};
}

BotoWiiU* boto_wiiu_open(const BotoWiiUHost* host, const BotoWiiUVulkan* vulkan,
                         const BotoWiiUVideo* video, const BotoWiiUFolders* folders, const char* path,
                         char* error, size_t error_size)
{
  std::lock_guard guard(s_life);
  auto game = std::make_unique<BotoWiiU>();
  try
  {
    if (s_game)
      throw std::runtime_error("A game is running already.");
    ActiveSettings::SetSpeedPercent(100);
    game->host = *host;
    s_log.SetTarget(game.get());
    cemuLog_setCallbacks(&s_log);
    InitOnce(*folders);

    WindowSystem::WindowInfo& window = WindowSystem::GetWindowInfo();
    window.app_active = window.pad_open = true;
    window.width = window.phys_width = video->width[BOTO_WIIU_TV];
    window.height = window.phys_height = video->height[BOTO_WIIU_TV];
    window.pad_width = window.phys_pad_width = video->width[BOTO_WIIU_GAMEPAD];
    window.pad_height = window.phys_pad_height = video->height[BOTO_WIIU_GAMEPAD];
    window.dpi_scale = window.pad_dpi_scale = 1.0;
    SetVulkanHost(*vulkan, *video);
    LatteView_SetRequested(video->stereo.mode != BOTO_WIIU_3D_OFF);
    LatteView_SetScreen(ViewScreen(video->stereo));
    VulkanRenderer::foveation_request({video->shading_rate_texel[0], video->shading_rate_texel[1]});

    MakePads(game->host);
    s_game = game.get();
    Mount(_utf8ToPath(path));
    Start(*game);
    return game.release();
  }
  catch (const std::exception& ex)
  {
    if (error && error_size)
      std::snprintf(error, error_size, "%s", ex.what());
    if (s_game == game.get())
    {
      Abandon();
      s_game = nullptr;
      DropPads();
    }
    s_log.SetTarget(s_game);
    return nullptr;
  }
}

void boto_wiiu_pause(BotoWiiU*, int paused)
{
  std::lock_guard guard(s_life);
  if (paused)
    CafeSystem::PauseTitle();
  else
    CafeSystem::ResumeTitle();
}

void boto_wiiu_speed(BotoWiiU*, int percent)
{
  ActiveSettings::SetSpeedPercent(static_cast<uint32>(std::clamp(percent, 10, 1000)));
}

void boto_wiiu_set_3d(BotoWiiU*, const BotoWiiU3D* stereo)
{
  LatteView_SetScreen(ViewScreen(*stereo));
}

void boto_wiiu_set_foveation(BotoWiiU*, const BotoWiiUFoveation* foveation)
{
  VulkanRenderer::foveation_set({foveation->on != 0, {foveation->centre[0], foveation->centre[1]},
                                 foveation->inner, foveation->middle, foveation->middle_rate,
                                 foveation->outer_rate});
}

int boto_wiiu_running(const BotoWiiU* wiiu)
{
  return wiiu->running;
}

const char* boto_wiiu_error(const BotoWiiU* wiiu)
{
  auto* const game = const_cast<BotoWiiU*>(wiiu);
  std::lock_guard guard(game->error_lock);
  return game->error.empty() ? nullptr : game->error.c_str();
}

void boto_wiiu_close(BotoWiiU* wiiu)
{
  if (!wiiu)
    return;
  std::lock_guard guard(s_life);
  End();
  DropPads();
  s_game = nullptr;
  s_log.SetTarget(nullptr);
  delete wiiu;
}

int boto_wiiu_api(void)
{
  return BOTO_WIIU_API;
}

/* The windows */

namespace
{
WindowSystem::WindowInfo s_window{};
}

namespace WindowSystem
{
void ShowErrorDialog(std::string_view message, std::string_view title, std::optional<ErrorCategory>)
{
  cemuLog_log(LogType::Force, "{}: {}", title.empty() ? "Error" : title, message);
  s_log.Send(1, message);
}
void Create() {}
WindowInfo& GetWindowInfo()
{
  return s_window;
}
void UpdateWindowTitles(bool, bool, double) {}
void GetWindowSize(int& w, int& h)
{
  w = s_window.width;
  h = s_window.height;
}
void GetPadWindowSize(int& w, int& h)
{
  w = s_window.pad_width;
  h = s_window.pad_height;
}
void GetWindowPhysSize(int& w, int& h)
{
  w = s_window.phys_width;
  h = s_window.phys_height;
}
void GetPadWindowPhysSize(int& w, int& h)
{
  w = s_window.phys_pad_width;
  h = s_window.phys_pad_height;
}
double GetWindowDPIScale()
{
  return s_window.dpi_scale;
}
double GetPadDPIScale()
{
  return s_window.pad_dpi_scale;
}
bool IsPadWindowOpen()
{
  return s_window.pad_open;
}
bool IsKeyDown(uint32)
{
  return false;
}
bool IsKeyDown(PlatformKeyCodes)
{
  return false;
}
std::string GetKeyCodeName(uint32 key)
{
  return fmt::format("key_{}", key);
}
bool InputConfigWindowHasFocus()
{
  return false;
}
void NotifyGameLoaded() {}
void NotifyGameExited() {}
void RefreshGameList() {}
bool IsFullScreen()
{
  return true;
}
void CaptureInput(const ControllerState&, const ControllerState&) {}
}  // namespace WindowSystem
