// Copyright 2026 Boto VR contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "VideoCommon/VR/FrameUI/UnlockSounds.h"

#include <algorithm>
#include <chrono>

#include "Common/Config/Config.h"
#include "Common/Crypto/SHA1.h"
#include "Common/FileUtil.h"
#include "Common/HttpRequest.h"
#include "Common/Logging/Log.h"
#include "Common/Thread.h"

#include "Core/Config/AchievementSettings.h"

#include "VideoCommon/VR/FrameUI/VrUi.h"

namespace VR::UI
{
namespace
{
using enum UnlockSoundGroup;

// At a commit: the address always has the same file.
#define ACHIEVEMENTS_REPO                                                                          \
  "https://raw.githubusercontent.com/PSerban93/Achievements/"                                      \
  "02f8e8e1ed01a083edd9a0003af1395b2bb2e743/sounds/"
#define RAINTERFACE_REPO                                                                           \
  "https://raw.githubusercontent.com/RetroAchievements/RAInterface/"                               \
  "9b999253eee5b5236f090405b9215c8c9eef00c4/overlay/"

constexpr std::array<UnlockSoundInfo, NUM_UNLOCK_SOUNDS> SOUNDS{{
    {"Off", General, nullptr},
    {"Level Up", General, "level-up.wav"},
    {"Chime", General, nullptr},
    {"Custom", General, "unlock.wav"},
    {"Dolphin", Emulators, "dolphin.wav"},
    {"DuckStation", Emulators, "duckstation.wav"},
    {"PPSSPP", Emulators, "ppsspp.wav"},
    {"RetroArch", Emulators, "retroarch.wav"},
    {"PS3 / PS4", Consoles, "ps3.wav", ACHIEVEMENTS_REPO "Playstation.wav",
     "813C1E2C63D796D4BD3F2BEB6E8F4F9A5079F7AE"},
    {"PS5", Consoles, "ps5.wav", ACHIEVEMENTS_REPO "Playstation5.wav",
     "A23B93EC1FE5C11C000B778CCE6F008759FF0A96"},
    {"PS5 Platinum", Consoles, "ps5-platinum.wav", ACHIEVEMENTS_REPO "Playstation5%20Platinum.wav",
     "B668777483C351E84B147C746C4B482310B39069"},
    {"Xbox 360", Consoles, "xbox-360.wav", RAINTERFACE_REPO "unlock.wav",
     "EB488A76217629F620E40287567D7E2B30337680"},
    {"Xbox One", Consoles, "xbox-one.wav", ACHIEVEMENTS_REPO "Xbox.v1.wav",
     "A9562B4F3DF1C5B3B091D2B0A3C15A9D0DEEAFC3"},
    {"Xbox One Rare", Consoles, "xbox-one-rare.wav", ACHIEVEMENTS_REPO "Xbox%20Rare.v1.wav",
     "DDBE1108111D177E44CCDC952E8A4D38B927FD13"},
    {"Steam Deck", Consoles, "steam-deck.wav", ACHIEVEMENTS_REPO "Steam%20Deck.wav",
     "3A78917CF9B1150CBA41B283598D40969F374991"},
}};
static_assert(static_cast<int>(UnlockSound::SteamDeck) == NUM_UNLOCK_SOUNDS - 1);
}  // namespace

std::span<const UnlockSoundInfo> GetUnlockSounds()
{
  return SOUNDS;
}

UnlockSound ToUnlockSound(int value)
{
  return value >= 0 && value < NUM_UNLOCK_SOUNDS ? static_cast<UnlockSound>(value) :
                                                   UnlockSound::LevelUp;
}

std::string GetUnlockSoundPath(UnlockSound sound)
{
  const UnlockSoundInfo& info = SOUNDS[static_cast<std::size_t>(sound)];
  if (!info.file)
    return {};
  const bool shipped = !info.url && sound != UnlockSound::Custom;
  return (shipped ? File::GetSysDirectory() : File::GetUserPath(D_USER_IDX)) + "Achievements/" +
         info.file;
}

std::array<int, 2> GetChosenUnlockSounds()
{
#ifdef USE_RETRO_ACHIEVEMENTS
  return {static_cast<int>(ToUnlockSound(Config::Get(Config::RA_UNLOCK_SOUND_GAMECUBE))),
          static_cast<int>(ToUnlockSound(Config::Get(Config::RA_UNLOCK_SOUND_WII)))};
#else
  return {};
#endif
}

void SetUnlockSound([[maybe_unused]] bool wii, [[maybe_unused]] int sound)
{
#ifdef USE_RETRO_ACHIEVEMENTS
  Config::SetBaseOrCurrent(wii ? Config::RA_UNLOCK_SOUND_WII : Config::RA_UNLOCK_SOUND_GAMECUBE,
                           sound);
#endif
}

UnlockSoundDownloads::~UnlockSoundDownloads()
{
  m_quit = true;
  if (m_thread.joinable())
    m_thread.join();
}

void UnlockSoundDownloads::Want(UnlockSound sound)
{
  if (!SOUNDS[static_cast<std::size_t>(sound)].url || File::Exists(GetUnlockSoundPath(sound)))
    return;
  std::lock_guard lock(m_mutex);
  if (std::ranges::contains(m_wanted, sound))
    return;
  m_wanted.push_back(sound);
  if (m_running)
    return;
  if (m_thread.joinable())
    m_thread.join();
  m_running = true;
  m_thread = std::thread([this] { Run(); });
}

void UnlockSoundDownloads::Run()
{
  Common::SetCurrentThreadName("Unlock Sounds");
  while (true)
  {
    UnlockSound sound;
    {
      std::lock_guard lock(m_mutex);
      if (m_wanted.empty() || m_quit)
      {
        m_running = false;
        return;
      }
      sound = m_wanted.front();
    }

    const UnlockSoundInfo& info = SOUNDS[static_cast<std::size_t>(sound)];
    const std::string path = GetUnlockSoundPath(sound);
    Common::HttpRequest http(std::chrono::seconds{10}, [this](s64, s64, s64, s64) { return !m_quit; });
    const auto reply = http.Get(info.url);
    const bool saved =
        reply &&
        Common::SHA1::DigestToString(Common::SHA1::CalculateDigest(*reply)) == info.sha1 &&
        File::CreateFullPath(path) &&
        File::WriteStringToFile(path, {reinterpret_cast<const char*>(reply->data()), reply->size()});
    if (saved)
    {
      INFO_LOG_FMT(ACHIEVEMENTS, "Unlock sound {} is there", info.name);
      m_arrived = static_cast<int>(sound);
    }
    else if (!m_quit)
    {
      WARN_LOG_FMT(ACHIEVEMENTS, "Unlock sound {} did not come", info.name);
      VrUi::PostAnswer("Could Not Download the Sound");
    }

    std::lock_guard lock(m_mutex);
    m_wanted.erase(m_wanted.begin());
  }
}
}  // namespace VR::UI
