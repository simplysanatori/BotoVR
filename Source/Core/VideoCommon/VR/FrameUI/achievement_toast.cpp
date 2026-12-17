// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// SPDX-License-Identifier: GPL-3.0-or-later

#include "VideoCommon/VR/FrameUI/achievement_toast.h"

#include <algorithm>
#include <utility>

namespace FrameXr::Achievements {

namespace {

constexpr int64_t kSecond = 1'000'000'000;
constexpr std::size_t kMaxRemembered = 64;

float Clamp01(float v) {
    return std::clamp(v, 0.0f, 1.0f);
}

float EaseOutCubic(float t) {
    const float u = 1.0f - Clamp01(t);
    return 1.0f - u * u * u;
}

float SmoothStep(float t) {
    t = Clamp01(t);
    return t * t * (3.0f - 2.0f * t);
}

/// The alpha and slide of the fade in alone.
Look Entering(int64_t age_ns) {
    if (age_ns >= kEnterNs) {
        return {1.0f, 0.0f};
    }
    const float e = EaseOutCubic(static_cast<float>(std::max<int64_t>(age_ns, 0)) /
                                 static_cast<float>(kEnterNs));
    return {e, 1.0f - e};
}

} // namespace

int64_t HoldNs(const Notice& notice) {
    switch (notice.kind) {
    case Kind::Unlocked:
        return 5 * kSecond;
    case Kind::Progress:
        return 3 * kSecond;
    case Kind::GameStart:
        return 4 * kSecond;
    case Kind::Mastered:
        return 6 * kSecond;
    case Kind::LeaderboardStarted:
    case Kind::LeaderboardFailed:
        return 3 * kSecond;
    case Kind::LeaderboardSubmitted:
        return 4 * kSecond;
    case Kind::Message:
        return notice.tone == Tone::Error ? 6 * kSecond : 4 * kSecond;
    }
    return 4 * kSecond;
}

Look LookAt(int64_t age_ns, int64_t hold_ns) {
    Look look = Entering(age_ns);
    if (age_ns >= hold_ns) {
        // Leaving: fades out and drifts on, over kExitNs from the end of the hold.
        const float t = Clamp01(static_cast<float>(age_ns - hold_ns) / static_cast<float>(kExitNs));
        look.alpha *= 1.0f - t * t;
        look.slide = std::max(look.slide, t);
    }
    return look;
}

float ProgressFill(float from, float to, int64_t age_ns) {
    const float t = SmoothStep(static_cast<float>(std::max<int64_t>(age_ns, 0)) /
                               static_cast<float>(kFillNs));
    return from + (to - from) * t;
}

float TimeLeft(int64_t age_ns, int64_t hold_ns) {
    // The bar runs from full at the end of the fade in to empty at the end of the hold.
    if (hold_ns <= kEnterNs) {
        return 0.0f;
    }
    const float t = static_cast<float>(age_ns - kEnterNs) / static_cast<float>(hold_ns - kEnterNs);
    return Clamp01(1.0f - t);
}

void NoticeQueue::Post(Notice notice, int64_t now_ns) {
    auto n = std::make_shared<const Notice>(std::move(notice));
    std::lock_guard lock(m_mutex);

    if (n->kind == Kind::Progress) {
        // The one on screen for this key: its bar moves on from where it is now.
        if (m_current && m_current->notice->kind == Kind::Progress &&
            m_current->notice->key == n->key) {
            m_current->fill_from = FillAt(*m_current, now_ns);
            m_current->fill_to = n->fraction;
            m_current->fill_start_ns = now_ns;
            m_current->notice = n;
            const int64_t age = now_ns - m_current->start_ns;
            m_current->hold_ns = std::max(m_current->hold_ns, age + HoldNs(*n));
            return;
        }
        float from = 0.0f;
        for (const auto& [key, fraction] : m_last_fraction) {
            if (key == n->key) {
                from = fraction;
            }
        }
        const auto waiting = std::find_if(m_progress.begin(), m_progress.end(), [&](const Waiting& w) {
            return w.notice->key == n->key;
        });
        if (waiting != m_progress.end()) {
            waiting->notice = n; // keeps where its bar starts
            return;
        }
        m_progress.push_back({n, from});
        if (m_progress.size() > kMaxProgress) {
            m_progress.pop_front();
        }
        return;
    }

    // Anything else: a progress notice on screen gives way to it.
    if (m_current && m_current->notice->kind == Kind::Progress) {
        const int64_t age = std::max<int64_t>(now_ns - m_current->start_ns, 0);
        m_current->hold_ns = std::min(m_current->hold_ns, age);
        const auto& shown = *m_current->notice;
        const float fill = FillAt(*m_current, now_ns);
        m_progress.erase(std::remove_if(m_progress.begin(), m_progress.end(),
                                        [&](const Waiting& w) { return w.notice->key == shown.key; }),
                         m_progress.end());
        m_progress.push_back({m_current->notice, fill});
        if (m_progress.size() > kMaxProgress) {
            m_progress.pop_front();
        }
    }
    if (n->kind != Kind::Unlocked) {
        const auto others = static_cast<std::size_t>(std::count_if(
            m_fifo.begin(), m_fifo.end(), [](const auto& f) { return f->kind != Kind::Unlocked; }));
        if (others >= kMaxOther) {
            const auto oldest = std::find_if(m_fifo.begin(), m_fifo.end(), [](const auto& f) {
                return f->kind != Kind::Unlocked;
            });
            m_fifo.erase(oldest);
        }
    }
    m_fifo.push_back(std::move(n));
}

void NoticeQueue::StartNext(int64_t now_ns) {
    if (!m_fifo.empty()) {
        auto next = std::move(m_fifo.front());
        m_fifo.pop_front();
        if (next->kind == Kind::Unlocked) {
            ++m_unlocks_started;
        }
        m_current = Showing{next, now_ns, HoldNs(*next)};
        return;
    }
    if (!m_progress.empty()) {
        Waiting next = std::move(m_progress.front());
        m_progress.pop_front();
        Showing s;
        s.notice = next.notice;
        s.start_ns = now_ns;
        s.hold_ns = HoldNs(*next.notice);
        s.fill_from = next.from;
        s.fill_to = next.notice->fraction;
        s.fill_start_ns = now_ns;
        m_current = std::move(s);
    }
}

int NoticeQueue::Update(int64_t now_ns) {
    std::lock_guard lock(m_mutex);
    if (m_current && now_ns >= m_current->start_ns + m_current->hold_ns + kExitNs) {
        if (m_current->notice->kind == Kind::Progress) {
            m_last_fraction.erase(std::remove_if(m_last_fraction.begin(), m_last_fraction.end(),
                                                 [&](const auto& p) {
                                                     return p.first == m_current->notice->key;
                                                 }),
                                  m_last_fraction.end());
            m_last_fraction.emplace_back(m_current->notice->key, m_current->notice->fraction);
            if (m_last_fraction.size() > kMaxRemembered) {
                m_last_fraction.erase(m_last_fraction.begin());
            }
        }
        m_current.reset();
    }
    if (!m_current) {
        StartNext(now_ns);
    }
    return std::exchange(m_unlocks_started, 0);
}

std::optional<NoticeQueue::Showing> NoticeQueue::Current() const {
    std::lock_guard lock(m_mutex);
    return m_current;
}

bool NoticeQueue::Idle() const {
    std::lock_guard lock(m_mutex);
    return !m_current && m_fifo.empty() && m_progress.empty();
}

float NoticeQueue::FillAt(const Showing& s, int64_t now_ns) {
    return ProgressFill(s.fill_from, s.fill_to, now_ns - s.fill_start_ns);
}

} // namespace FrameXr::Achievements
