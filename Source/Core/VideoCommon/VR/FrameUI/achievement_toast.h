// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// SPDX-License-Identifier: GPL-3.0-or-later

// The RetroAchievements pop-up: plain data for each kind of notice, a thread-safe queue of them,
// and the pure animation curves. Takes no emulator, RetroAchievements client or Dolphin Core types,
// so any emulator in the family can post into it (see achievement_draw.h, achievement_place.h and
// achievement_sound.h for the rest).

#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace FrameXr::Achievements {

/// A badge picture: straight (not premultiplied) RGBA8, `w` x `h` pixels, rows top down. Empty
/// (w or h 0) for none: the card then shows a neutral placeholder.
struct Badge {
    int w = 0;
    int h = 0;
    std::vector<uint8_t> rgba;
    bool Empty() const { return w <= 0 || h <= 0 || rgba.size() < static_cast<std::size_t>(w) * h * 4; }
};

/// What a notice is about. Each kind has its own heading and fields (see Notice).
enum class Kind : uint8_t {
    Unlocked,           ///< an achievement was earned
    Progress,           ///< an achievement's progress moved (a bar, "12/50 · 24%")
    GameStart,          ///< a game was started: its title, unlocked of total, points
    Mastered,           ///< every achievement of the game (hardcore: Mastered, else Completed)
    LeaderboardStarted, ///< a leaderboard attempt started
    LeaderboardFailed,  ///< a leaderboard attempt failed
    LeaderboardSubmitted, ///< a leaderboard attempt was submitted (its value)
    Message,            ///< signed in, connection lost, an error
};

enum class Tone : uint8_t { Info, Warning, Error };

/// One notice. The fields used depend on `kind`:
///  - Unlocked: key (achievement id), title, description, points, badge, hardcore.
///  - Progress: key, title, badge, value (measured text such as "12/50", may be empty),
///    fraction (0..1, the new progress), hardcore.
///  - GameStart: title (game), badge, unlocked, total, points.
///  - Mastered: title (game), badge, unlocked, total, points, hardcore.
///  - LeaderboardStarted / LeaderboardFailed: key, title (leaderboard).
///  - LeaderboardSubmitted: key, title, value.
///  - Message: title (the text), description (optional), tone.
struct Notice {
    Kind kind = Kind::Message;
    uint32_t key = 0;
    bool hardcore = false;
    std::string title;
    std::string description;
    std::string value;
    float fraction = 0.0f;
    int unlocked = 0;
    int total = 0;
    uint32_t points = 0;
    Tone tone = Tone::Info;
    Badge badge;
};

// How long each notice stays after it has settled (before it fades out), in nanoseconds.
constexpr int64_t kEnterNs = 350'000'000;  ///< slide and fade in
constexpr int64_t kExitNs = 300'000'000;   ///< fade out, after the hold
constexpr int64_t kFillNs = 600'000'000;   ///< a progress bar's move from old to new
int64_t HoldNs(const Notice& notice);

/// Where a notice is in its life: alpha 0..1, and `slide` 1 when it is off its place (entering
/// or leaving) and 0 when settled. The slide goes up or down, the caller's choice.
struct Look {
    float alpha = 0.0f;
    float slide = 1.0f;
};
/// `age_ns` since it began to show; `hold_ns` as HoldNs, or as the queue shortened it.
Look LookAt(int64_t age_ns, int64_t hold_ns);

/// A progress bar's fill at `age_ns` since its move began: eases from `from` to `to` over kFillNs.
float ProgressFill(float from, float to, int64_t age_ns);

/// The unlock's timer bar: 1 at the start of its hold, 0 at its end, linear.
float TimeLeft(int64_t age_ns, int64_t hold_ns);

/// The queue. Post from any thread; Update and Current from the drawing thread, once a frame,
/// with the same monotonic clock (nanoseconds). Rules:
///  - Unlocks are never dropped and show one after another, in the order they were posted.
///  - Other notices (game start, leaderboards, messages) queue in order, at most kMaxOther of
///    them; the oldest is dropped when more come.
///  - A progress notice replaces an older one for the same key, whether it is showing or waiting.
///    It shows only when nothing else is waiting, and it never holds back an unlock or another
///    notice: one arriving while a progress notice shows ends that notice (it waits again, with
///    its latest value, if it is still wanted).
///  - At most kMaxProgress progress keys wait; the oldest is dropped.
class NoticeQueue {
public:
    static constexpr std::size_t kMaxOther = 8;
    static constexpr std::size_t kMaxProgress = 4;

    /// What is on screen now.
    struct Showing {
        std::shared_ptr<const Notice> notice;
        int64_t start_ns = 0;
        int64_t hold_ns = 0;
        float fill_from = 0.0f; ///< a progress bar's move (Progress only)
        float fill_to = 0.0f;
        int64_t fill_start_ns = 0;
    };

    /// Adds a notice; thread-safe, never blocks for long.
    void Post(Notice notice, int64_t now_ns);
    /// Moves the queue on: ends the notice that has held its time, starts the next. Returns how
    /// many unlocks began to show since the last call (one sound each).
    int Update(int64_t now_ns);
    /// The notice on screen (still fading out, if it is leaving), or nothing.
    std::optional<Showing> Current() const;
    /// Whether nothing is shown or waiting.
    bool Idle() const;
    /// The fill to draw for a progress bar now.
    static float FillAt(const Showing& s, int64_t now_ns);

private:
    struct Waiting {
        std::shared_ptr<const Notice> notice;
        float from = 0.0f; ///< the bar's start when it shows
    };

    void StartNext(int64_t now_ns);
    void EndProgressFor(int64_t now_ns);

    mutable std::mutex m_mutex;
    std::deque<std::shared_ptr<const Notice>> m_fifo; ///< unlocks and the others, in order
    std::deque<Waiting> m_progress;                   ///< waiting progress, one per key
    std::optional<Showing> m_current;
    std::vector<std::pair<uint32_t, float>> m_last_fraction; ///< last shown, by key (progress)
    int m_unlocks_started = 0;
};

} // namespace FrameXr::Achievements
