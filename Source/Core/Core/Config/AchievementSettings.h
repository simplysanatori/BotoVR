// Copyright 2023 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#ifdef USE_RETRO_ACHIEVEMENTS

#include "Common/Config/Config.h"

namespace Config
{
// Configuration Information
extern const Info<bool> RA_ENABLED;
extern const Info<std::string> RA_USERNAME;
extern const Info<std::string> RA_HOST_URL;
extern const Info<std::string> RA_API_TOKEN;
extern const Info<bool> RA_HARDCORE_ENABLED;
extern const Info<bool> RA_UNOFFICIAL_ENABLED;
extern const Info<bool> RA_ENCORE_ENABLED;
extern const Info<bool> RA_SPECTATOR_ENABLED;
extern const Info<bool> RA_LEADERBOARD_TRACKER_ENABLED;
extern const Info<bool> RA_CHALLENGE_INDICATORS_ENABLED;
extern const Info<bool> RA_DISCORD_PRESENCE_ENABLED;
extern const Info<bool> RA_PROGRESS_ENABLED;
extern const Info<bool> RA_SOUND_ENABLED;
extern const Info<int> RA_RICH_PRESENCE_INTERVAL;
// Boto VR's pop-ups in the headset.
extern const Info<bool> RA_POPUPS_ENABLED;
// 0 to 6: Top Left, Top Middle, Top Right, Centre, Bottom Left, Bottom Middle, Bottom Right.
extern const Info<int> RA_POPUP_POSITION;
// VR::UI::UnlockSound.
extern const Info<int> RA_UNLOCK_SOUND_GAMECUBE;
extern const Info<int> RA_UNLOCK_SOUND_WII;
}  // namespace Config

#endif  // USE_RETRO_ACHIEVEMENTS
