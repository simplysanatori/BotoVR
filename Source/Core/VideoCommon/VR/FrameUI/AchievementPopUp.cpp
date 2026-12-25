// Copyright 2026 Boto VR contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "VideoCommon/VR/FrameUI/AchievementPopUp.h"

#include <algorithm>
#include <mutex>
#include <utility>

#include "Common/FileUtil.h"
#include "Common/Logging/Log.h"

#include "Core/AchievementManager.h"
#include "Core/Config/AchievementSettings.h"
#include "Core/System.h"

#include "VideoCommon/VR/FrameUI/achievement_sound.h"
#include "VideoCommon/VR/FrameUI/md3.h"
#include "VideoCommon/VR/FrameUI/md3_fonts.h"

namespace VR::UI
{
namespace Ach = FrameXr::Achievements;

namespace
{
constexpr s64 MOVING_INTERVAL_NS = 33'000'000;
constexpr s64 IDLE_INTERVAL_NS = 100'000'000;
constexpr std::size_t MAX_BADGES = 5;
constexpr std::size_t MAX_ATTEMPTS = 2;

Ach::Spot GetSpot()
{
#ifdef USE_RETRO_ACHIEVEMENTS
  return Ach::SpotFromIndex(Config::Get(Config::RA_POPUP_POSITION)).value_or(Ach::Spot::TopRight);
#else
  return Ach::Spot::TopRight;
#endif
}

#ifdef USE_RETRO_ACHIEVEMENTS
Ach::Badge ToBadge(const AchievementManager::Badge* badge)
{
  if (!badge || badge->data.empty())
    return {};
  return {static_cast<int>(badge->width), static_cast<int>(badge->height),
          {badge->data.begin(), badge->data.end()}};
}

Ach::Notice ToNotice(const AchievementManager::Notice& from)
{
  using Kind = AchievementManager::Notice::Kind;
  Ach::Notice to;
  switch (from.kind)
  {
  case Kind::Unlocked:
    to.kind = Ach::Kind::Unlocked;
    break;
  case Kind::Progress:
    to.kind = Ach::Kind::Progress;
    break;
  case Kind::GameStart:
    to.kind = Ach::Kind::GameStart;
    break;
  case Kind::Mastered:
    to.kind = Ach::Kind::Mastered;
    break;
  case Kind::LeaderboardStarted:
    to.kind = Ach::Kind::LeaderboardStarted;
    break;
  case Kind::LeaderboardFailed:
    to.kind = Ach::Kind::LeaderboardFailed;
    break;
  case Kind::LeaderboardSubmitted:
    to.kind = Ach::Kind::LeaderboardSubmitted;
    break;
  }
  to.key = from.id;
  to.hardcore = from.hardcore;
  to.title = from.title;
  to.description = from.description;
  to.value = from.value;
  to.fraction = from.percent / 100.0f;
  to.unlocked = static_cast<int>(from.unlocked);
  to.total = static_cast<int>(from.total);
  to.points = from.points;
  to.badge = ToBadge(from.badge);
  return to;
}
#endif
}  // namespace

AchievementPopUp::AchievementPopUp()
{
#ifdef USE_RETRO_ACHIEVEMENTS
  m_hook = AchievementManager::GetInstance().notice_event.Register(
      [this](const AchievementManager::Notice& notice) {
        if (Config::Get(Config::RA_POPUPS_ENABLED))
        {
          m_queue.Post(ToNotice(notice), m_now_ns);
          m_moving = true;
        }
        else if (notice.kind == AchievementManager::Notice::Kind::Unlocked)
        {
          m_unlocked = true;
        }
      });
#endif
}

AchievementPopUp::~AchievementPopUp()
{
  m_hook.reset();
  Ach::Sound::Shutdown();
}

void AchievementPopUp::UpdateSounds()
{
  const std::array<int, 2> chosen = GetChosenUnlockSounds();
  for (std::size_t i = 0; i < chosen.size(); ++i)
  {
    if (std::exchange(m_chosen[i], chosen[i]) != chosen[i])
      m_downloads.Want(ToUnlockSound(chosen[i]));
  }

  if (const int pressed = m_preview.exchange(-1); pressed >= 0)
  {
    const UnlockSound sound = ToUnlockSound(pressed);
    const std::string path = GetUnlockSoundPath(sound);
    const bool waits = GetUnlockSounds()[static_cast<std::size_t>(sound)].url && !File::Exists(path);
    m_preview_waits = waits ? pressed : -1;
    // The player's own file can be another one by now.
    m_loaded.reset();
    if (waits)
      m_downloads.Want(sound);
    else
      PlaySound(sound);
  }
  if (const int arrived = m_downloads.TakeArrived(); arrived >= 0 && arrived == m_preview_waits)
  {
    m_preview_waits = -1;
    PlaySound(ToUnlockSound(arrived));
  }
}

void AchievementPopUp::PlaySound(UnlockSound sound)
{
  if (sound == UnlockSound::Off)
    return;
  std::string path = GetUnlockSoundPath(sound);
  if (!path.empty() && !File::Exists(path))
    path = GetUnlockSoundPath(UnlockSound::LevelUp);
  if (m_loaded != path)
  {
    Ach::Sound::Prepare(path);
    m_loaded = path;
  }
  Ach::Sound::PlayUnlock();
}

bool AchievementPopUp::WantsDraw(s64 now_ns)
{
  m_now_ns = now_ns;
  if (now_ns - m_asked_ns < (m_moving ? MOVING_INTERVAL_NS : IDLE_INTERVAL_NS))
    return false;
  m_asked_ns = now_ns;
  return true;
}

bool AchievementPopUp::ReadIndicators(s64 now_ns)
{
#ifdef USE_RETRO_ACHIEVEMENTS
  Indicators now;
  auto& manager = AchievementManager::GetInstance();
  std::lock_guard lock(manager.GetLock());
  if (manager.IsGameLoaded())
  {
    if (Config::Get(Config::RA_CHALLENGE_INDICATORS_ENABLED))
      now.challenges = m_challenge_badges.Update(manager.GetActiveChallenges(), now_ns, MAX_BADGES);
    now.attempts = manager.GetActiveLeaderboards();
    if (now.attempts.size() > MAX_ATTEMPTS)
      now.attempts.resize(MAX_ATTEMPTS);
  }
  else
  {
    m_challenge_badges.Reset();
  }
  if (now.challenges == m_indicators.challenges && now.attempts == m_indicators.attempts)
    return false;
  if (std::ranges::equal(now.challenges, m_indicators.challenges, {}, &ChallengeBadges::Badge::id,
                         &ChallengeBadges::Badge::id))
  {
    now.badges = std::move(m_indicators.badges);
  }
  else
  {
    for (const ChallengeBadges::Badge& badge : now.challenges)
      now.badges.push_back(ToBadge(&manager.GetAchievementBadge(badge.id, false)));
  }
  m_indicators = std::move(now);
  return true;
#else
  return false;
#endif
}

void AchievementPopUp::DrawIndicators(frame_xr::ui::Canvas* canvas, Ach::Spot spot) const
{
  using namespace FrameXr::Menu;
  constexpr float HEIGHT = 48.0f;
  constexpr float GAP = 8.0f;
  constexpr float TEXT = 18.0f;
  constexpr float PADDING = 14.0f;
  canvas->Init(Ach::CardPixelsW(PX_PER_DP), Ach::CardPixelsH(PX_PER_DP));
  canvas->Clear(frame_xr::ui::rgb(0, 0, 0, 0.0f));
  Kit kit(PX_PER_DP);
  kit.Begin(*canvas);

  std::vector<float> widths;
  float total = 0.0f;
  for (const std::string& text : m_indicators.attempts)
    widths.push_back(kit.TextWidthSized(TEXT, true, text) + PADDING * 2.0f);
  for (std::size_t i = 0; i < m_indicators.badges.size(); ++i)
    widths.push_back(HEIGHT);
  // What does not fit is left out.
  std::size_t count = 0;
  for (; count < widths.size(); ++count)
  {
    const float more = widths[count] + (count ? GAP : 0.0f);
    if (total + more > Ach::kCardWidthDp)
      break;
    total += more;
  }

  // At the same edge as the pop-up.
  const Ach::SpotSigns signs = Ach::SignsOf(spot);
  const float room = Ach::kCardWidthDp - total;
  float x = signs.across < 0 ? 0.0f : signs.across > 0 ? room : room * 0.5f;
  const float y = signs.up > 0 ? 0.0f :
                  signs.up < 0 ? Ach::kCardHeightDp - HEIGHT :
                                 (Ach::kCardHeightDp - HEIGHT) * 0.5f;
  for (std::size_t i = 0; i < count; ++i)
  {
    const Rect box{x, y, x + widths[i], y + HEIGHT};
    const float alpha = i < m_indicators.attempts.size() ?
                            1.0f :
                            m_indicators.challenges[i - m_indicators.attempts.size()].alpha;
    kit.Fill(box, 14.0f, Tok::kSurfaceContainerHigh, 0.85f * alpha);
    if (i < m_indicators.attempts.size())
    {
      kit.TextSized(box.Cx(), box.Cy() + TEXT * 0.35f, TEXT, true, Tok::kOnSurface,
                    m_indicators.attempts[i], 1, 1.0f);
    }
    else if (const Ach::Badge& badge = m_indicators.badges[i - m_indicators.attempts.size()];
             !badge.Empty())
    {
      kit.ImageFit(badge.rgba.data(), badge.w, badge.h,
                   {box.x0 + 4.0f, box.y0 + 4.0f, box.x1 - 4.0f, box.y1 - 4.0f}, 10.0f, alpha);
    }
    else
    {
      kit.Icon(box.Cx(), box.Cy(), 24.0f, Icon::kStar, true, Tok::kPrimary, alpha);
    }
    x = box.x1 + GAP;
  }
}

bool AchievementPopUp::Draw(s64 now_ns, bool hold, frame_xr::ui::Canvas* canvas, Picture* picture)
{
  UpdateSounds();
  const Ach::Spot spot = GetSpot();
  if (!hold || m_queue.Current())
  {
    if (m_queue.Update(now_ns) > 0)
      m_unlocked = true;
  }
  if (m_unlocked.exchange(false))
  {
    PlaySound(ToUnlockSound(
        GetChosenUnlockSounds()[Core::System::GetInstance().IsWii() ? 1 : 0]));
  }
  m_moving = !m_queue.Idle();

  if (const auto showing = m_queue.Current())
  {
    if (std::exchange(m_current, showing->notice) != showing->notice)
      ++m_notice;
    const s64 age = now_ns - showing->start_ns;
    Ach::DrawNotice(*canvas, PX_PER_DP, *showing->notice,
                    {.alpha = Ach::LookAt(age, showing->hold_ns).alpha,
                     .fill = Ach::NoticeQueue::FillAt(*showing, now_ns),
                     .time_left = Ach::TimeLeft(age, showing->hold_ns)});
    *picture = {true, m_notice, spot, showing->start_ns, showing->hold_ns};
    m_was_shown = true;
    m_was_notice = true;
    return true;
  }
  m_current.reset();

  const bool changed = ReadIndicators(now_ns) || std::exchange(m_last_spot, spot) != spot;
  if (std::ranges::any_of(m_indicators.challenges, [](const auto& b) { return b.alpha < 1.0f; }))
    m_moving = true;
  const bool shown = !m_indicators.challenges.empty() || !m_indicators.attempts.empty();
  if (!changed && !m_was_notice && shown == m_was_shown)
    return false;
  m_was_notice = false;
  m_was_shown = shown;
  if (shown)
    DrawIndicators(canvas, spot);
  *picture = {shown, 0, spot, 0, 0};
  return true;
}

FrameXr::Vis::Toast::Placed AchievementPopUp::Place(const Picture& picture, s64 now_ns,
                                                    const Eyes& eyes,
                                                    const FrameXr::Input::Posef& head,
                                                    const FrameXr::Input::PanelQuad* screen)
{
  // One place for all of its time: it does not jump as the head turns.
  const bool choose = m_placed != picture.notice || m_placed_on_screen != (screen != nullptr) ||
                      m_wanted != picture.spot;
  Ach::Resolved resolved;
  if (choose)
  {
    m_placed = picture.notice;
    m_placed_on_screen = screen != nullptr;
    m_wanted = picture.spot;
    m_spot = picture.spot;
    m_distance = Ach::kImmersiveDistance;
    if (eyes)
    {
      resolved = screen ? Ach::ResolveOnScreen(*eyes, screen->pose, picture.spot, screen->width_m,
                                               screen->height_m, screen->curve_radius,
                                               Ach::kCardAspect) :
                          Ach::ResolveImmersive(*eyes, head, picture.spot, Ach::kImmersiveWidth,
                                                Ach::kCardAspect);
      if (resolved.used != Ach::Used::Spot)
        m_spot = Ach::Spot::Centre;
      if (resolved.used == Ach::Used::Ahead)
        m_distance = Ach::kImmersiveFarDistance;
    }
  }

  FrameXr::Vis::Toast::Placed placed;
  if (screen)
  {
    placed = Ach::OnScreenSpot(screen->pose, m_spot, screen->width_m, screen->height_m,
                               screen->curve_radius, Ach::kCardAspect);
  }
  else
  {
    placed = Ach::ImmersiveSpot(head, m_spot, m_distance,
                                Ach::kImmersiveWidth * m_distance / Ach::kImmersiveDistance,
                                Ach::kCardAspect);
    m_pose = choose ? placed.pose :
                      Ach::FollowStep(m_pose, placed.pose,
                                      std::clamp(static_cast<float>(now_ns - m_pose_ns) * 1e-9f,
                                                 0.0f, 0.1f));
    m_pose_ns = now_ns;
    placed.pose = m_pose;
  }

  if (choose)
  {
    INFO_LOG_FMT(ACHIEVEMENTS, "Pop-up {}: spot {} of {}, {}, at {:.2f} {:.2f} {:.2f}, {:.2f} m wide",
                 picture.notice, static_cast<int>(m_spot), static_cast<int>(picture.spot),
                 screen ? "on the screen" : "in view", placed.pose.position.x,
                 placed.pose.position.y, placed.pose.position.z, placed.width);
  }

  if (picture.notice != 0)
  {
    const float slide = Ach::LookAt(now_ns - picture.start_ns, picture.hold_ns).slide;
    const float way = Ach::SignsOf(m_spot).up > 0 ? 1.0f : -1.0f;
    placed.pose.position =
        placed.pose.position +
        FrameXr::Input::Rotate(placed.pose.orientation, {0.0f, way * slide * placed.height * 0.3f, 0.0f});
  }
  return placed;
}
}  // namespace VR::UI
