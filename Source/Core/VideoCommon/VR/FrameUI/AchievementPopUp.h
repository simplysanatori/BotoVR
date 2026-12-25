// Copyright 2026 Boto VR contributors
// SPDX-License-Identifier: GPL-2.0-or-later

// RetroAchievements in the headset: the pop-ups (achievement_*.h) fed from AchievementManager, and
// in their place, while none shows, the badges of active challenges and the leaderboard attempts.

#pragma once

#include <array>
#include <atomic>
#include <optional>
#include <string>
#include <vector>

#include "Common/CommonTypes.h"
#include "Common/HookableEvent.h"

#include "VideoCommon/VR/FrameUI/achievement_draw.h"
#include "VideoCommon/VR/FrameUI/achievement_place.h"
#include "VideoCommon/ChallengeBadges.h"
#include "VideoCommon/VR/FrameUI/UnlockSounds.h"
#include "VideoCommon/VR/FrameUI/achievement_toast.h"

namespace VR::UI
{
class AchievementPopUp
{
public:
  static constexpr float PX_PER_DP = 2.5f;

  // What the picture is, and where in its time.
  struct Picture
  {
    bool shown = false;
    u32 notice = 0;  // counts them; 0: the challenges and attempts
    FrameXr::Achievements::Spot spot = FrameXr::Achievements::Spot::TopRight;
    s64 start_ns = 0;
    s64 hold_ns = 0;
  };

  AchievementPopUp();
  ~AchievementPopUp();

  // Any thread. Plays it, when it is there.
  void Preview(UnlockSound sound) { m_preview = static_cast<int>(sound); }

  // Pacing thread. Whether it is time for another picture.
  bool WantsDraw(s64 now_ns);
  // The drawing thread. `hold`: nothing new starts (the menu is open). False: as it was.
  bool Draw(s64 now_ns, bool hold, frame_xr::ui::Canvas* canvas, Picture* picture);

  // Pacing thread: where it goes now. `screen`: the game's, or null in Immersive.
  using Eyes = std::optional<std::array<FrameXr::Vis::EyeFov, 2>>;
  FrameXr::Vis::Toast::Placed Place(const Picture& picture, s64 now_ns, const Eyes& eyes,
                                    const FrameXr::Input::Posef& head,
                                    const FrameXr::Input::PanelQuad* screen);

private:
  struct Indicators
  {
    std::vector<FrameXr::Achievements::Badge> badges;
    std::vector<ChallengeBadges::Badge> challenges;
    std::vector<std::string> attempts;
  };

  // The drawing thread. Downloads what is chosen, plays what was pressed in the menu.
  void UpdateSounds();
  void PlaySound(UnlockSound sound);

  bool ReadIndicators(s64 now_ns);
  void DrawIndicators(frame_xr::ui::Canvas* canvas, FrameXr::Achievements::Spot spot) const;

  FrameXr::Achievements::NoticeQueue m_queue;
  std::atomic<s64> m_now_ns = 0;
  std::atomic<bool> m_moving = false;  // a notice shows or waits, or a badge fades
  s64 m_asked_ns = 0;

  std::atomic<int> m_preview = -1;      // pressed in the menu
  std::atomic<bool> m_unlocked = false;  // with Pop-Ups off
  // The drawing thread's.
  UnlockSoundDownloads m_downloads;
  std::array<int, 2> m_chosen{};
  int m_preview_waits = -1;  // for its file
  std::optional<std::string> m_loaded;

  // The drawing thread's.
  ChallengeBadges m_challenge_badges;
  Indicators m_indicators;
  bool m_was_shown = false;
  bool m_was_notice = false;
  u32 m_notice = 0;
  std::shared_ptr<const FrameXr::Achievements::Notice> m_current;
  FrameXr::Achievements::Spot m_last_spot = FrameXr::Achievements::Spot::TopRight;

  // The pacing thread's.
  std::optional<u32> m_placed;  // the notice m_spot is of
  bool m_placed_on_screen = false;
  FrameXr::Achievements::Spot m_wanted = FrameXr::Achievements::Spot::TopRight;
  FrameXr::Achievements::Spot m_spot = FrameXr::Achievements::Spot::TopRight;
  float m_distance = 0.0f;
  FrameXr::Input::Posef m_pose;
  s64 m_pose_ns = 0;

  // Last, so that it goes first.
  Common::EventHook m_hook;
};
}  // namespace VR::UI
