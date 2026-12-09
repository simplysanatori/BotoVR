// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// SPDX-License-Identifier: GPL-3.0-or-later

// Motion Clarity, from Azahar VR (frame_xr/motion_clarity.h): which display refreshes show the
// game's picture and which a black one in its place, so that a 60 FPS game on 120 Hz shows each
// picture once, like a CRT. The rules here are Azahar VR's as they are; only the parts for the
// 3DS's two screens and its test switches are left out. In Boto VR the screen of Stereoscopic 3D
// flashes (OpenXRManager::FrameThreadLoop); a picture is a frame the video thread published.
//
//   - each new picture is shown on the first refresh it is on view; on the refreshes after, an
//     opaque black image takes the screen's place (same pose, size and shape), so the layer list
//     keeps its shape from refresh to refresh;
//   - only at the game's full rate, learnt from the pictures: at 30 a second it is held (shown on
//     every refresh, as with it off), since 25 % of the light flickering at 30 Hz is worse;
//   - in the VR menu, a pause, while the rate is learnt and for a late picture, the newest picture
//     is lit on a fixed beat (every other refresh at 120 Hz), so the brightness never steps;
//   - only at a whole number of refreshes a 60 FPS picture (RateGate): 120 Hz, not 72, 90 or 144.
//
// Pure (unit tested: VRMotionClarityTest).

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

namespace FrameXr::MotionClarity {

enum class Slow : uint8_t {
    Hold,  ///< as without it: every refresh (the default)
    Twice, ///< on the first 2 refreshes of each picture (Azahar VR's test switch; not used here)
};

/// Why a refresh shows the picture or the backing (counted for the log).
enum class Why : uint8_t {
    Off,      ///< Motion Clarity not in effect: shown (held as before)
    Unsteady, ///< menu, keyboard, pause, the bottom screen in focus: shown (flash2: on the beat)
    Learning, ///< the picture rate is not known yet: shown (flash2: on the beat)
    Slow,     ///< under the full rate: shown (Slow::Hold)
    Fresh,    ///< the first refresh of a new picture: shown
    Second,   ///< Slow::Twice: the picture's second refresh: shown
    Late,     ///< no new picture past the time one was due: shown again (flash2: on the beat)
    Dark,     ///< shown already, or not its beat yet: the backing
    Gap,      ///< flash2: no picture this refresh (a swapchain made anew): nothing drawn
    Count
};
inline constexpr std::size_t kWhyCount = static_cast<std::size_t>(Why::Count);

inline const char* WhyName(Why w) {
    switch (w) {
    case Why::Off:
        return "off";
    case Why::Unsteady:
        return "menu or pause";
    case Why::Learning:
        return "rate not known yet";
    case Why::Slow:
        return "slow game, held";
    case Why::Fresh:
        return "new picture";
    case Why::Second:
        return "second refresh";
    case Why::Late:
        return "late, held";
    case Why::Dark:
        return "backing";
    case Why::Gap:
        return "no picture";
    default:
        return "?";
    }
}

/// One refresh's facts (XR thread, while building the layers).
struct Refresh {
    bool on = false;      ///< InEffect
    bool steady = false;  ///< playing: no menu, keyboard, pause or bottom screen in focus
    uint64_t picture = 0; ///< the game picture on view this refresh (0: none)
    /// flash2: the refresh's display time (XrTime, ns), for how long a gap without a picture
    /// lasts (kGapKeepNs); 0 not known (a gap then forgets the rate).
    int64_t time_ns = 0;
    /// flash2: the display period (ns), for the beat (Scheduler::Beat: 60 pictures a second);
    /// 0 not known (every other refresh).
    int64_t period_ns = 0;
};

struct Decision {
    bool show = true; ///< false: the backing in the screen's place
    Why why = Why::Off;
};

/// The rate rules, in display refreshes per game picture (the mean over the last kHistory).
/// Full rate: 2 at 60 pictures on 120 Hz (1.5 on 90 Hz). Entered at or under kFastEnter (48 a
/// second and more on 120 Hz), left above kFastLeave (under 40), so a game that hovers in
/// between does not change brightness back and forth. Twice applies up to kTwiceMax (24 a second
/// and more on 120 Hz); slower games are held.
inline constexpr std::size_t kHistory = 8;
inline constexpr float kFastEnter = 2.5f;
inline constexpr float kFastLeave = 3.0f;
inline constexpr float kTwiceMax = 5.0f;
/// An interval longer than this many refreshes is not counted (a stall or a loading screen is not
/// the game's rate; 10 pictures a second at 120 Hz).
inline constexpr uint32_t kMaxInterval = 12;
/// flash3 (report 70, session 573): an interval of twice the full rate's or more (4 refreshes at
/// 60 pictures on 120 Hz) while the game is fast or the rate is being learnt is a hitch (a race
/// starting, a savestate loaded, a dropped frame), not the game's rate: it stays out of the
/// history and the late picture flashes on the beat (Why::Late). One hitch of 11 or more in the
/// history took the mean over kFastLeave and held the screen lit (Slow::Hold) until it left the
/// history again: a brightness step after Quick Load (19 refreshes lit) and at race starts.
/// A game that really runs slower is learnt from a run of kSlowRun such intervals in a row, each
/// within kSlowSpread of the run's first (8 of 4 +-1 at 30 pictures on 120 Hz): then the history
/// is that run and the rate rules decide (Hold) as before.
inline constexpr uint32_t kSlowRun = 8;
inline constexpr uint32_t kSlowSpread = 1;
/// flash2: a gap without a game picture up to this long keeps the learnt rate: a swapchain made
/// anew (a Dynamic Resolution step) has no image for a refresh or two, and relearning the rate
/// after it held about 18 refreshes lit (150 ms), a bright flash at every step. A longer gap (a
/// game stopped, another starting) learns the next game's rate anew.
inline constexpr int64_t kGapKeepNs = 500'000'000;
/// flash2: the beat of the states not played at a known rate (Scheduler::Beat): 60 pictures a
/// second, a game's full rate.
inline constexpr double kDefaultRate = 60.0;

/// AzaharFrame bfidr (the owner, 2026-11-17: Black Frame Insertion only at 120 Hz): it flashes
/// only where a full-rate picture (kDefaultRate a second) is on view a whole number of refreshes,
/// 2 or more, within kEvenTolerance: 2 at 120 Hz (the 3DS's 59.8 pictures: 2.006), 4 at 240 Hz.
/// At 72 Hz (1.2), 90 Hz (1.5) or 144 Hz (2.4) the scheduler's full-rate rule (kFastEnter) would
/// engage too, with pictures lit at uneven spacing: there the picture is shown without flashing
/// (as with the setting off), and the frame loop logs why once. A period not known (0) is taken as
/// before (the beat's 2).
inline constexpr double kEvenTolerance = 0.05;
inline double RefreshesPerPicture(int64_t period_ns) {
    return period_ns > 0 ? 1e9 / kDefaultRate / static_cast<double>(period_ns) : 2.0;
}
inline bool EvenRate(int64_t period_ns) {
    const double per = RefreshesPerPicture(period_ns);
    const double whole = std::round(per);
    return whole >= 2.0 && std::abs(per - whole) <= kEvenTolerance;
}

/// AzaharFrame bfidr: the display's rate in whole Hz while Black Frame Insertion does not flash
/// at it (the rows' "Needs 120 Hz" note), else 0 (120 Hz, or not known).
inline int UnevenHz(int64_t period_ns) {
    return period_ns > 0 && !EvenRate(period_ns)
               ? static_cast<int>(std::lround(1e9 / static_cast<double>(period_ns)))
               : 0;
}

/// AzaharFrame bfidr: the frame loop's gate (app.cpp, each frame): `asked` is the setting of the
/// mode on view (InEffect, the override included, and not held), `period_ns` the runtime's
/// predicted display period. On only at an EvenRate; `say` is the line to log this frame: Held
/// once when it is asked for at an uneven rate, Again once when the rate allows it back.
/// The rate it goes by is the first one it sees, then a new one only once it has held for
/// kSettleFrames frames in a row: a single frame's prediction (the runtime predicts about 60 Hz
/// for a frame now and then, e.g. when Black Frame Insertion is turned on) is not a change of
/// rate, and logged "60 Hz" / "allows it again" pairs at each toggle.
class RateGate {
public:
    /// About a quarter of a second at 120 Hz.
    static constexpr int kSettleFrames = 30;
    enum class Say { None, Held, Again };
    struct Out {
        bool on = false;
        Say say = Say::None;
    };
    Out Next(bool asked, int64_t period_ns) {
        const bool now_even = EvenRate(period_ns);
        if (!known_) {
            known_ = true;
            even_ = now_even;
        } else if (now_even != even_) {
            if (++streak_ >= kSettleFrames) {
                even_ = now_even;
                streak_ = 0;
            }
        } else {
            streak_ = 0;
        }
        const bool even = even_;
        Out out{asked && even, Say::None};
        if (asked && !even && !held_said_) {
            held_said_ = true;
            out.say = Say::Held;
        } else if (even && held_said_) {
            held_said_ = false;
            out.say = Say::Again;
        }
        return out;
    }

private:
    bool held_said_ = false;
    bool known_ = false;
    bool even_ = true;
    int streak_ = 0;
};

class Scheduler {
public:
    explicit Scheduler(Slow slow = Slow::Hold) : slow_(slow) {}

    void SetSlow(Slow slow) {
        slow_ = slow;
    }

    /// The decision for this refresh. Follows the pictures whether or not it is on, so turning
    /// it on never hides a new picture and the rate is known at once.
    Decision Next(const Refresh& r) {
        if (r.picture == 0) {
            Gap(r.time_ns);
            // Nothing is drawn; the next picture is lit at once (flash2: flashing goes on).
            since_lit_ = kLongAgo;
            credit_ = 0.0f;
            return {true, r.on ? Why::Gap : Why::Off};
        }
        last_picture_ns_ = r.time_ns;
        if (r.picture != picture_) {
            if (picture_ != 0 && clean_) {
                Push(age_ + 1, r.period_ns);
            }
            picture_ = r.picture;
            age_ = 0;
            clean_ = r.steady; // an interval counts only when the whole of it was played
            lits_ = 0;
        } else {
            age_ = std::min<uint32_t>(age_ + 1, 1000);
            clean_ = clean_ && r.steady;
        }
        UpdateRate();
        since_lit_ = std::min<uint32_t>(since_lit_ + 1, kLongAgo);
        const Decision d = Decide(r);
        if (d.show) {
            lits_ = std::min<uint32_t>(lits_ + 1, 1000);
            since_lit_ = 0;
        }
        return d;
    }

    /// flash3: intervals taken for hitches (kept out of the history) since the start.
    uint32_t Hitches() const {
        return hitches_;
    }
    /// Refreshes per picture, the mean of the last kHistory (0: fewer known).
    float Mean() const {
        return filled_ < kHistory ? 0.0f : mean_;
    }
    /// Whether the game runs at the full rate (flashed once per picture).
    bool Fast() const {
        return filled_ >= kHistory && fast_;
    }
    /// The age (refreshes since a picture was first on view) from which it is shown again when
    /// no new one has come: one refresh after the next was due (the mean, rounded), so the screen
    /// is never dark longer than one picture's time. 3 at 60 pictures on 120 Hz, also with the
    /// odd dropped frame in the mean; 5 at 30 (Slow::Twice).
    uint32_t LateAfter() const {
        const float mean = filled_ < kHistory ? 2.0f : mean_;
        return std::max<uint32_t>(2, static_cast<uint32_t>(std::lround(mean))) + 1;
    }
    /// flash2: refreshes per lit refresh on the beat (the states that are not played at a known
    /// rate, and repeats of a late picture): the full rate, kDefaultRate pictures a second, at
    /// `period_ns` (2 at 120 Hz, the share of light of a 60 a second game in play, and of a 30
    /// one with Slow::Twice; 2.4 at 144 Hz), else 2. Not the learnt mean: a dropped picture in it
    /// would dim a menu or a stall. Never under 1.
    static float Beat(int64_t period_ns) {
        if (period_ns > 0) {
            return std::max(1.0f, static_cast<float>(1e9 / kDefaultRate /
                                                     static_cast<double>(period_ns)));
        }
        return 2.0f;
    }

private:
    static constexpr uint32_t kLongAgo = 1000;

    /// The rules, after the picture and the rate are followed. flash2: the share of light is
    /// the same in every state that is not held (Slow::Hold, off): a new picture is lit once
    /// the beat allows it (not on the refresh after a lit one at 60 pictures on 120 Hz, so the
    /// menu's beat hands over to the game's pictures with no two lit refreshes in a row); in play
    /// at a known rate a picture shown once waits for the next as before, until one refresh
    /// after it was due (LateAfter), and is shown again then; otherwise (the menu, a pause, the
    /// keyboard, the bottom screen in focus, learning, a picture shown again late) the newest
    /// picture is lit on the beat (Beat: every other refresh at 120 Hz).
    Decision Decide(const Refresh& r) {
        if (!r.on) {
            credit_ = 0.0f;
            return {true, Why::Off};
        }
        const bool known = filled_ >= kHistory;
        if (known && !fast_) {
            if (slow_ == Slow::Hold || mean_ > kTwiceMax) {
                credit_ = 0.0f;
                return {true, Why::Slow}; // held, as without it (also in the menu)
            }
            if (r.steady) { // Slow::Twice in play: the picture's first 2 refreshes
                credit_ = 0.0f;
                if (age_ < 2) {
                    return {true, age_ == 0 ? Why::Fresh : Why::Second};
                }
                if (age_ >= LateAfter()) {
                    return {true, Why::Late};
                }
                return {false, Why::Dark};
            }
        }
        const bool playing = r.steady && known; // at the full rate here
        const Why held = !r.steady ? Why::Unsteady : !known ? Why::Learning : Why::Late;
        const float beat = Beat(r.period_ns);
        if (lits_ == 0) {
            // A new picture: lit once half a refresh short of the beat has passed since the last
            // lit refresh (at 120 Hz: not right after one; at 90 Hz, 1.5 a picture: at once).
            if (static_cast<float>(since_lit_) + 0.5f >= beat) {
                credit_ = 0.0f;
                return {true, playing ? Why::Fresh : held};
            }
            credit_ += 1.0f / beat;
            return {false, Why::Dark};
        }
        if (playing && lits_ == 1) {
            // Shown once: the next picture is waited for until one refresh past its time.
            credit_ = 0.0f;
            if (since_lit_ < LateAfter()) {
                return {false, Why::Dark};
            }
            return {true, Why::Late};
        }
        // On the beat: the credit of 1 / beat a refresh since the last lit one reaches 1.
        credit_ += 1.0f / beat;
        if (credit_ >= 1.0f - 1e-4f) {
            credit_ = std::max(0.0f, credit_ - 1.0f);
            return {true, held};
        }
        return {false, Why::Dark};
    }

    /// flash2: no game picture this refresh. A short gap (kGapKeepNs since the last picture: a
    /// swapchain made anew) keeps the rate, and the next picture is a new one at once (the gap is
    /// not an interval), so flashing goes on with it; a longer one (no game, a new one starting),
    /// or one with no time, learns the next picture's rate anew.
    void Gap(int64_t now_ns) {
        if (now_ns != 0 && last_picture_ns_ != 0 && now_ns - last_picture_ns_ <= kGapKeepNs) {
            picture_ = 0;
            age_ = 0;
            clean_ = false;
            lits_ = 0;
            return;
        }
        Forget();
    }
    void Forget() {
        picture_ = 0;
        age_ = 0;
        clean_ = false;
        filled_ = 0;
        next_ = 0;
        fast_ = false;
        mean_ = 0.0f;
        last_picture_ns_ = 0;
        lits_ = 0;
        run_ = 0; // flash3
    }
    /// A played interval (refreshes a picture was on view). flash3: while the game is fast, or
    /// the rate is being learnt, one of twice the full rate's or more is a hitch (kSlowRun): kept
    /// out of the history unless it is part of a steady run of them (a slower game).
    void Push(uint32_t interval, int64_t period_ns) {
        if (interval > kMaxInterval) {
            run_ = 0;
            return; // a stall or a loading screen, not the game's rate
        }
        const bool known = filled_ >= kHistory;
        if (known && !fast_) {
            Add(interval); // a slow game's own rate (and its way back to the full one)
            return;
        }
        // The full rate's interval: the learnt mean, or the beat while learning (2 at 120 Hz).
        const float full = known ? mean_ : Beat(period_ns);
        const bool hitch = static_cast<float>(interval) >= std::round(2.0f * full);
        const uint32_t first = run_values_[0];
        const bool fits =
            run_ > 0 && (interval > first ? interval - first : first - interval) <= kSlowSpread;
        if (hitch || fits) {
            if (!fits) {
                run_ = 0; // a new run starts at this interval
            }
            run_values_[run_ % kSlowRun] = interval;
            run_++;
            if (run_ >= kSlowRun) {
                // A steady run: the game's rate now. The history becomes the run.
                for (std::size_t i = 0; i < kHistory; i++) {
                    history_[i] = run_values_[i % kSlowRun];
                }
                filled_ = kHistory;
                next_ = 0;
                run_ = 0;
                return;
            }
            if (hitch) {
                hitches_++;
                return; // a hitch: not the game's rate (yet)
            }
        } else {
            run_ = 0;
        }
        Add(interval);
    }
    void Add(uint32_t interval) {
        history_[next_] = interval;
        next_ = (next_ + 1) % kHistory;
        filled_ = std::min<std::size_t>(filled_ + 1, kHistory);
    }
    void UpdateRate() {
        if (filled_ < kHistory) {
            fast_ = false;
            return;
        }
        uint32_t sum = 0;
        for (const uint32_t h : history_) {
            sum += h;
        }
        mean_ = static_cast<float>(sum) / static_cast<float>(kHistory);
        fast_ = fast_ ? mean_ <= kFastLeave : mean_ <= kFastEnter;
    }

    Slow slow_;
    uint64_t picture_ = 0;
    uint32_t age_ = 0;   ///< refreshes since `picture_` was first on view
    bool clean_ = false; ///< `picture_` has been on view only while steady
    std::array<uint32_t, kHistory> history_{};
    std::size_t filled_ = 0, next_ = 0;
    bool fast_ = false;
    float mean_ = 0.0f;
    int64_t last_picture_ns_ = 0; ///< flash2: the time of the last refresh with a picture
    uint32_t lits_ = 0;              ///< flash2: refreshes `picture_` has been lit on
    uint32_t since_lit_ = kLongAgo;  ///< flash2: refreshes since the last lit one (1: the last)
    float credit_ = 0.0f;            ///< flash2: the beat's share since the last lit refresh
    /// flash3: the run of long intervals (Push): its length and values (run_values_[0] its first).
    uint32_t run_ = 0;
    std::array<uint32_t, kSlowRun> run_values_{};
    uint32_t hitches_ = 0;
};

/// Boto VR: the game's own rate must be a whole number of refreshes a picture too, within
/// kEvenGameTolerance (the odd dropped frame in the mean). A PAL game's 50 pictures a second on
/// 120 Hz (2.4 refreshes each) counts as the full rate for the Scheduler, and would flash at
/// uneven spacing: it is held. A mean not known yet (0) passes, for the Scheduler's learning beat.
inline constexpr float kEvenGameTolerance = 0.2f;
inline bool EvenGameRate(float mean) {
    return mean <= 0.0f || std::abs(mean - std::round(mean)) <= kEvenGameTolerance;
}

/// The share of refreshes that show a picture (the rest show the backing), for the log and the
/// brightness the player sees: the time-averaged light of the screen is this share of what the
/// hold gives (Talbot-Plateau: a flicker above fusion looks as bright as its mean).
inline float LitShare(uint32_t shown, uint32_t dark) {
    const uint32_t all = shown + dark;
    return all == 0 ? 1.0f : static_cast<float>(shown) / static_cast<float>(all);
}

} // namespace FrameXr::MotionClarity
