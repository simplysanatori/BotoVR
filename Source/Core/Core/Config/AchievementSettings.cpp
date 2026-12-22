// Copyright 2023 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#ifdef USE_RETRO_ACHIEVEMENTS
#include "Core/Config/AchievementSettings.h"

#include <string>

namespace Config
{
// Configuration Information
const Info<bool> RA_ENABLED{{System::Achievements, "Achievements", "Enabled"}, false};
const Info<std::string> RA_HOST_URL{{System::Achievements, "Achievements", "HostUrl"}, ""};
const Info<std::string> RA_USERNAME{{System::Achievements, "Achievements", "Username"}, ""};
const Info<std::string> RA_API_TOKEN{{System::Achievements, "Achievements", "ApiToken"}, ""};
// Off, unlike Dolphin's: hardcore mode turns off the VR patches, save states and VR / Flat switching.
const Info<bool> RA_HARDCORE_ENABLED{{System::Achievements, "Achievements", "HardcoreEnabled"},
                                     false};
const Info<bool> RA_UNOFFICIAL_ENABLED{{System::Achievements, "Achievements", "UnofficialEnabled"},
                                       false};
const Info<bool> RA_ENCORE_ENABLED{{System::Achievements, "Achievements", "EncoreEnabled"}, false};
const Info<bool> RA_SPECTATOR_ENABLED{{System::Achievements, "Achievements", "SpectatorEnabled"},
                                      false};
const Info<bool> RA_LEADERBOARD_TRACKER_ENABLED{
    {System::Achievements, "Achievements", "LeaderboardTrackerEnabled"}, true};
const Info<bool> RA_CHALLENGE_INDICATORS_ENABLED{
    {System::Achievements, "Achievements", "ChallengeIndicatorsEnabled"}, true};
const Info<bool> RA_DISCORD_PRESENCE_ENABLED{
    {System::Achievements, "Achievements", "DiscordPresenceEnabled"}, false};
const Info<bool> RA_PROGRESS_ENABLED{{System::Achievements, "Achievements", "ProgressEnabled"},
                                     true};
const Info<bool> RA_SOUND_ENABLED{{System::Achievements, "Achievements", "SoundFeedback"}, true};
const Info<int> RA_RICH_PRESENCE_INTERVAL{
    {System::Achievements, "Achievements", "RichPresenceUpdateInterval"}, 10};
const Info<bool> RA_POPUPS_ENABLED{{System::Achievements, "Achievements", "PopUpsEnabled"}, true};
const Info<int> RA_POPUP_POSITION{{System::Achievements, "Achievements", "PopUpPosition"}, 2};
const Info<int> RA_UNLOCK_SOUND_GAMECUBE{
    {System::Achievements, "Achievements", "UnlockSoundGameCube"}, 1};
const Info<int> RA_UNLOCK_SOUND_WII{{System::Achievements, "Achievements", "UnlockSoundWii"}, 1};
}  // namespace Config

#endif  // USE_RETRO_ACHIEVEMENTS
