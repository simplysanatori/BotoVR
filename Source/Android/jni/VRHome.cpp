// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// The VR home of a standalone headset (VideoCommon/VR/VRHome.h) and the VR menu's Games tab: the
// list of the player's games, as DolphinQt/VRGames.cpp makes it on a PC. A game chosen at the home
// is taken by VrHomeActivity, which starts it as the app starts any game; one chosen in a game
// takes its place (MainAndroid.cpp).

#include <jni.h>

#if defined(ENABLE_VR)

#include "jni/VRHome.h"

#include <algorithm>
#include <atomic>
#include <ctime>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <fmt/format.h>

#include "Common/CommonPaths.h"
#include "Common/Config/Config.h"
#include "Common/FileUtil.h"
#include "Common/IOFile.h"
#include "Core/AchievementManager.h"
#include "Core/Config/MainSettings.h"
#include "Core/Config/UISettings.h"
#include "Core/ConfigManager.h"
#include "Core/Core.h"
#include "Core/Movie.h"
#include "Core/N64/N64Library.h"
#include "Core/NetPlayProto.h"
#include "Core/SelfUpdate/SelfUpdate.h"
#include "Core/System.h"
#include "Core/TimePlayed.h"
#include "Core/TitleDatabase.h"
#include "Core/WiiU/WiiULibrary.h"
#include "DiscIO/Enums.h"
#include "UICommon/GameCovers.h"
#include "UICommon/GameFile.h"
#include "UICommon/GameFileCache.h"
#include "UICommon/ProblemReport.h"
#include "UICommon/VRGames.h"
#include "VideoCommon/VR/FrameUI/GamesHost.h"
#include "VideoCommon/VR/FrameUI/VrUi.h"
#include "VideoCommon/VR/OpenXRManager.h"
#include "VideoCommon/VR/VRHome.h"
#include "jni/AndroidCommon/AndroidCommon.h"
#include "jni/AndroidCommon/IDCache.h"

namespace
{
constexpr u32 MESSAGE_MS = 5000;
constexpr u64 MAX_IMAGE_BYTES = 32 << 20;

using GameList = std::vector<std::shared_ptr<const UICommon::GameFile>>;

// The home's host jobs run on its own thread, its start and stop on the activity's.
std::mutex s_host_mutex;
// From the first of an EmulationActivity's games to the last, also between two of them.
bool s_in_game = false;

using StartGame = std::function<void(std::vector<std::string> paths)>;

// Host thread only (the home's host jobs, under s_host_mutex; a game's emulation thread).
class HomeGames
{
public:
  HomeGames() : m_store(File::GetUserPath(D_CONFIG_IDX) + "VRGames.ini") {}

  void SetGames(GameList games)
  {
    m_games = std::move(games);
    Publish();
  }

  void Publish()
  {
    const TimePlayed time_played;
    auto list = std::make_shared<const FrameXr::Menu::GamesSnapshot>(
        m_list.Make(m_games, {m_titles, m_store, time_played, m_missing}));
    std::string running;
    if (!Core::IsUninitialized(Core::System::GetInstance()))
      running = UICommon::FindRunningVRGame(*list, m_running, SConfig::GetInstance().GetGameID());
    VR::UI::PublishGames(std::move(list), std::move(running));
  }

  std::shared_ptr<const UICommon::GameFile> Find(const std::string& path) const
  {
    const auto it = std::ranges::find(m_games, path, &UICommon::GameFile::GetFilePath);
    return it == m_games.end() ? nullptr : *it;
  }

  std::string Play(const std::string& path);
  void ToggleFavourite(const std::string& path);
  void ChooseCover(const std::string& path, VR::UI::CoverChoice choice, const std::string& image);
  void SetCover(const std::string& path, UICommon::VRGameStore::Cover cover);
  const GameList& GetGames() const { return m_games; }
  void SetStart(StartGame start) { m_start = std::move(start); }
  void SetRunning(const std::string& path) { m_running = path; }

private:
  std::vector<std::string> GetPaths(const std::string& path) const;

  GameList m_games;
  StartGame m_start;
  std::string m_running;
  UICommon::VRGameStore m_store;
  UICommon::VRGameList m_list;
  Core::TitleDatabase m_titles;
  std::set<std::string> m_missing;
};

// Kept from the home to a game and back, with the last list.
std::unique_ptr<HomeGames> s_games;
std::mutex s_play_mutex;
std::vector<std::string> s_play;  // the game VrHomeActivity is to start
std::atomic<bool> s_worker_stop{false};
std::mutex s_worker_mutex;
std::vector<std::thread> s_workers;

void RunWorker(std::function<void()> work)
{
  std::lock_guard lock(s_worker_mutex);
  s_workers.emplace_back(std::move(work));
}

void JoinWorkers()
{
  s_worker_stop = true;
  std::vector<std::thread> workers;
  {
    std::lock_guard lock(s_worker_mutex);
    workers = std::move(s_workers);
  }
  for (std::thread& worker : workers)
    worker.join();
  s_worker_stop = false;
}

// Not on the host thread: a folder on the headset's storage is slow to read.
void Scan()
{
  RunWorker([] {
    const std::vector<std::string> folders = Config::GetIsoPaths();
    std::vector<std::string_view> views(folders.begin(), folders.end());
    const std::vector<std::string> paths =
        UICommon::FindAllGamePaths(views, Config::Get(Config::MAIN_RECURSIVE_ISO_PATHS));
    UICommon::GameFileCache cache;
    cache.Load();
    bool changed = cache.Update(paths, {}, {}, s_worker_stop);
    changed |= cache.UpdateAdditionalMetadata(UICommon::GameFileCache::GameUpdatedFn{}, s_worker_stop);
    if (s_worker_stop)
      return;
    if (changed)
      cache.Save();
    GameList games;
    for (const std::string& path : paths)
    {
      if (auto game = cache.Find(path))
        games.push_back(std::move(game));
    }
    Core::QueueHostJob(
        [games = std::move(games)](Core::System&) mutable {
          if (s_games)
            s_games->SetGames(std::move(games));
        },
        true);
  });
}

void AddFolder(const std::string& path)
{
  std::vector<std::string> paths = Config::GetIsoPaths();
  if (std::ranges::find(paths, path) != paths.end())
  {
    VR::UI::VrUi::PostToast("Folder Already Added", MESSAGE_MS);
    return;
  }
  paths.push_back(path);
  Config::SetIsoPaths(paths);
  Config::Save();
  VR::UI::VrUi::PostToast("Folder Added", MESSAGE_MS);
  Scan();
}

// Box, Title or Snap for one game, or the default one for all that lack it.
void DownloadCovers(GameList games, UICommon::CoverKind kind, bool one)
{
  RunWorker([games = std::move(games), kind, one] {
    int found = 0;
    int done = 0;
    for (const auto& game : games)
    {
      if (s_worker_stop)
        break;
      if (!one)
      {
        VR::UI::SetThumbnailsDownload(
            {.percent = done++ * 100 / static_cast<int>(games.size())});
      }
      if (game->DownloadCover(kind))
        ++found;
    }
    if (!one)
      VR::UI::SetThumbnailsDownload({});
    if (s_worker_stop)
      return;
    Core::QueueHostJob(
        [games, kind, one, found](Core::System&) {
          if (!s_games)
            return;
          using Cover = UICommon::VRGameStore::Cover;
          if (one && found == 1)
          {
            s_games->SetCover(games.front()->GetFilePath(),
                              kind == UICommon::CoverKind::Title ? Cover::Title :
                              kind == UICommon::CoverKind::Snap  ? Cover::Snap :
                                                                   Cover::Box);
            return;
          }
          if (one || found == 0)
            VR::UI::VrUi::PostToast(one ? "No Covers Found" : "No Thumbnails Found", MESSAGE_MS);
          else if (found == 1)
            VR::UI::VrUi::PostToast("Thumbnails for 1 Game Downloaded", MESSAGE_MS);
          else
            VR::UI::VrUi::PostToast(fmt::format("Thumbnails for {} Games Downloaded", found),
                                    MESSAGE_MS);
          // The games' own covers are read again (Scan).
          Scan();
        },
        true);
  });
}

// A PNG or JPEG as a PNG of at most `side`. Empty: it is neither.
std::vector<u8> ReadImage(const std::string& path, int side)
{
  JNIEnv* env = IDCache::GetEnvForThread();
  jstring j_path = ToJString(env, path);
  const auto png = static_cast<jbyteArray>(env->CallStaticObjectMethod(
      IDCache::GetNativeLibraryClass(), IDCache::GetReadImageAsPng(), j_path, side));
  env->DeleteLocalRef(j_path);
  if (!png)
    return {};
  std::vector<u8> data(env->GetArrayLength(png));
  env->GetByteArrayRegion(png, 0, static_cast<jsize>(data.size()),
                          reinterpret_cast<jbyte*>(data.data()));
  env->DeleteLocalRef(png);
  return data;
}

// With its second disc, as DolphinQt's list finds it.
std::vector<std::string> HomeGames::GetPaths(const std::string& path) const
{
  const auto game = Find(path);
  if (!game || !DiscIO::IsDisc(game->GetPlatform()))
    return {path};
  std::string second;
  for (const auto& other : m_games)
  {
    if (other->GetGameID() != game->GetGameID() || other->GetDiscNumber() == game->GetDiscNumber())
      continue;
    second = other->GetFilePath();
    if (other->GetRevision() == game->GetRevision())
      break;
  }
  if (second.empty())
    return {path};
  return {path, std::move(second)};
}

// Why the running game cannot be left for this one, in MainWindow::PlayFromVR's words, or empty.
std::string GetRefusal(const std::string& path)
{
  Core::System& system = Core::System::GetInstance();
  const Core::State state = Core::GetState(system);
  if (state != Core::State::Running && state != Core::State::Paused)
    return "Wait Until the Game Runs";
  if (AchievementManager::GetInstance().IsHardcoreModeActive())
    return "Not in Hardcore Mode. Close the Game First.";
  if (NetPlay::IsNetPlayRunning())
    return "Not During NetPlay";
  if (system.GetMovie().IsMovieActive())
    return "Not During a Recording";
  const UICommon::GameFile file(path);
  if (!file.IsValid())
    return "Could Not Read the Game's File";
  if (file.GetPlatform() == DiscIO::Platform::N64)
    return N64::GetBootError();
  if (file.GetPlatform() == DiscIO::Platform::WiiU)
    return WiiU::GetBootError();
  return {};
}

std::string HomeGames::Play(const std::string& path)
{
  if (!File::Exists(path))
  {
    m_missing.insert(path);
    Publish();
    return "File Not Found";
  }
  m_missing.erase(path);
  if (s_in_game)
  {
    if (std::string refusal = GetRefusal(path); !refusal.empty())
      return refusal;
  }
  if (const auto game = Find(path))
    m_store.SetLastPlayed(UICommon::GetVRGameKey(*game), std::time(nullptr));
  m_start(GetPaths(path));
  return {};
}

void HomeGames::ToggleFavourite(const std::string& path)
{
  const auto game = Find(path);
  if (!game)
    return;
  const std::string key = UICommon::GetVRGameKey(*game);
  m_store.SetFavourite(key, !m_store.IsFavourite(key));
  Publish();
}

void HomeGames::SetCover(const std::string& path, UICommon::VRGameStore::Cover cover)
{
  const auto game = Find(path);
  if (!game)
    return;
  m_store.SetCover(UICommon::GetVRGameKey(*game), cover);
  m_list.CoverChanged(path);
  Publish();
}

void HomeGames::ChooseCover(const std::string& path, VR::UI::CoverChoice choice,
                            const std::string& image)
{
  using VR::UI::CoverChoice;
  using Cover = UICommon::VRGameStore::Cover;
  const auto game = Find(path);
  if (!game)
    return;
  switch (choice)
  {
  case CoverChoice::Default:
    SetCover(path, Cover::Default);
    File::Delete(UICommon::GetOwnCoverPath(UICommon::GetVRGameKey(*game)),
                 File::IfAbsentBehavior::NoConsoleWarning);
    break;
  case CoverChoice::None:
    SetCover(path, Cover::None);
    break;
  case CoverChoice::Box:
    DownloadCovers({game}, UICommon::CoverKind::Box, true);
    break;
  case CoverChoice::Title:
    DownloadCovers({game}, UICommon::CoverKind::Title, true);
    break;
  case CoverChoice::Snap:
    DownloadCovers({game}, UICommon::CoverKind::Snap, true);
    break;
  case CoverChoice::Own:
  {
    if (File::GetSize(image) > MAX_IMAGE_BYTES)
    {
      VR::UI::VrUi::PostToast("Image Too Large", MESSAGE_MS);
      break;
    }
    const std::vector<u8> png = ReadImage(image, UICommon::COVER_MAX_HEIGHT);
    if (png.empty())
    {
      VR::UI::VrUi::PostToast("Not a PNG or JPEG Image", MESSAGE_MS);
      break;
    }
    if (!UICommon::StoreCover(png, UICommon::GetOwnCoverPath(UICommon::GetVRGameKey(*game))))
    {
      VR::UI::VrUi::PostToast("The Image Could Not Be Kept", MESSAGE_MS);
      break;
    }
    SetCover(path, Cover::Own);
    break;
  }
  }
}

std::string GetClipboardText()
{
  JNIEnv* env = IDCache::GetEnvForThread();
  const auto text = static_cast<jstring>(env->CallStaticObjectMethod(
      IDCache::GetNativeLibraryClass(), IDCache::GetGetClipboardText()));
  std::string result = GetJString(env, text);
  env->DeleteLocalRef(text);
  return result;
}

void SetHost(StartGame start)
{
  if (!s_games)
    s_games = std::make_unique<HomeGames>();
  s_games->SetStart(std::move(start));
  VR::UI::SetGamesHost(
      {.play = [](const std::string& path) { return s_games->Play(path); },
       .toggle_favourite = [](const std::string& path) { s_games->ToggleFavourite(path); },
       .choose_cover = [](const std::string& path, VR::UI::CoverChoice choice,
                          const std::string& image) { s_games->ChooseCover(path, choice, image); },
       .add_folder = [](const std::string& path) { AddFolder(path); },
       .download_thumbnails =
           [] {
             if (VR::UI::GetThumbnailsDownload().percent >= 0)
               return;
             // Only the games that lack one, as the PC's list does.
             GameList lacking;
             for (const auto& game : s_games->GetGames())
             {
               const std::string id = game->GetCoverID();
               if (!id.empty() && !File::Exists(UICommon::GetCoverPath(id)))
                 lacking.push_back(game);
             }
             if (lacking.empty())
             {
               VR::UI::VrUi::PostToast("No Thumbnails to Download", MESSAGE_MS);
               return;
             }
             VR::UI::SetThumbnailsDownload({.percent = 0});
             VR::UI::VrUi::PostToast("Downloading Thumbnails", MESSAGE_MS);
             DownloadCovers(std::move(lacking), UICommon::CoverKind::Box, false);
           },
       .publish = [] { s_games->Publish(); },
       .rescan = [] { Scan(); },
       .clipboard = &GetClipboardText});
}

// What a PC's window asks at the start (ProblemReportDialog), in the home's menu. Once.
void AskAboutCrash()
{
  std::optional<ProblemReport::LastRun> run = ProblemReport::TakePending();
  if (!run)
    return;
  const ProblemReport::Kind kind = ProblemReport::Classify(*run);
  VR::UI::CrashQuestion question{"Boto VR Closed Unexpectedly",
                                 {"Reason: " + ProblemReport::ReasonText(kind)}};
  if (!run->game.title.empty())
    question.lines.push_back("Game: " + run->game.title);
  VR::UI::SetCrashQuestion(std::move(question), [run = std::move(*run)] {
    return ProblemReport::SaveCrashForVRMenu(run);
  });
}

void ClearHost()
{
  JoinWorkers();
  VR::UI::SetGamesHost({});
}
}  // namespace

namespace VRHome
{
void EnterGame(std::function<void(std::vector<std::string> paths)> start)
{
  std::lock_guard guard(s_host_mutex);
  s_in_game = true;
  SetHost(std::move(start));
  // Not started from the home.
  if (s_games->GetGames().empty())
    Scan();
}

void LeaveGame()
{
  std::lock_guard guard(s_host_mutex);
  ClearHost();
  s_games->SetRunning({});
  s_in_game = false;
}

void SetRunning(const std::string& path)
{
  s_games->SetRunning(path);
}

void Publish()
{
  if (s_in_game)
    s_games->Publish();
}
}  // namespace VRHome

extern "C" {

JNIEXPORT jboolean JNICALL Java_org_dolphinemu_dolphinemu_vr_VrHome_start(JNIEnv* env, jclass,
                                                                          jobject activity)
{
  {
    std::lock_guard guard(s_host_mutex);
    if (s_in_game || VR::Home::IsRunning() || !Core::IsUninitialized(Core::System::GetInstance()))
    {
      return JNI_FALSE;
    }
    JavaVM* vm = nullptr;
    env->GetJavaVM(&vm);
    VR::OpenXRManager::SetAndroidAppInfo(vm, env, activity);
    SetHost([](std::vector<std::string> paths) {
      std::lock_guard lock(s_play_mutex);
      s_play = std::move(paths);
    });
    Scan();
    AskAboutCrash();
    // At most once a day, on a thread of its own; the menu's Games tab shows what it finds.
    SelfUpdate::Check();
  }
  return static_cast<jboolean>(VR::Home::Start([] {
    std::lock_guard guard(s_host_mutex);
    Core::HostDispatchJobs(Core::System::GetInstance());
  }));
}

JNIEXPORT void JNICALL Java_org_dolphinemu_dolphinemu_vr_VrHome_stop(JNIEnv* env, jclass)
{
  VR::Home::Stop();
  std::lock_guard guard(s_host_mutex);
  ClearHost();
  VR::OpenXRManager::ClearAndroidAppInfo(env);
}

JNIEXPORT jboolean JNICALL Java_org_dolphinemu_dolphinemu_vr_VrHome_isRunning(JNIEnv*, jclass)
{
  return static_cast<jboolean>(VR::Home::IsRunning());
}

JNIEXPORT jstring JNICALL Java_org_dolphinemu_dolphinemu_vr_VrHome_getFailure(JNIEnv* env, jclass)
{
  return ToJString(env, VR::Home::GetFailure());
}

// The game chosen in the menu and its second disc, once; null: none.
JNIEXPORT jobjectArray JNICALL Java_org_dolphinemu_dolphinemu_vr_VrHome_takeGame(JNIEnv* env,
                                                                                 jclass)
{
  std::vector<std::string> paths;
  {
    std::lock_guard lock(s_play_mutex);
    paths = std::exchange(s_play, {});
  }
  return paths.empty() ? nullptr : SpanToJStringArray(env, std::span<const std::string>(paths));
}

// The downloaded and checked APK of an update, once, for Android's installer; null: none.
JNIEXPORT jstring JNICALL Java_org_dolphinemu_dolphinemu_vr_VrHome_takeUpdate(JNIEnv* env, jclass)
{
  const std::string path = SelfUpdate::TakeApk();
  return path.empty() ? nullptr : ToJString(env, path);
}

// Android did not install it: the menu offers it again.
JNIEXPORT void JNICALL Java_org_dolphinemu_dolphinemu_vr_VrHome_updateFailed(JNIEnv*, jclass)
{
  SelfUpdate::InstallFailed();
}
}

#endif
