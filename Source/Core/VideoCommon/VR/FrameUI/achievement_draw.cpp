// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// SPDX-License-Identifier: GPL-3.0-or-later

#include "VideoCommon/VR/FrameUI/achievement_draw.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "VideoCommon/VR/FrameUI/md3.h"
#include "VideoCommon/VR/FrameUI/md3_fonts.h"
#include "VideoCommon/VR/FrameUI/ui_ttf.h"

namespace FrameXr::Achievements {

namespace {

using Menu::Kit;
using Menu::Rect;
namespace Tok = Menu::Tok;

constexpr uint32_t kGold = 0xF2C14E;     ///< hardcore's accent
constexpr float kTextX = 100.0f;         ///< the text column's left edge (dp)
constexpr float kTextRight = 340.0f;     ///< and right edge
constexpr float kTextW = kTextRight - kTextX;
constexpr float kBadge = 64.0f;
constexpr float kBarX0 = kTextX;         ///< a progress bar's track
constexpr float kBarW = 120.0f;
constexpr float kBarH = 6.0f;
constexpr float kBarGap = 10.0f;
constexpr float kBarMinW = 60.0f;

// Baselines (dp from the card's top).
constexpr float kHeadingY = 38.0f;
constexpr float kTitleY = 62.0f;
constexpr float kBodyY = 82.0f;
constexpr float kBodyLineH = 16.0f;
constexpr float kBarY = 92.0f;
constexpr float kLabelY = 101.0f;
constexpr float kTimerY0 = 108.0f;
constexpr float kTimerY1 = 111.0f;

// The regular text sizes (dp).
constexpr float kHeadingPt = 13.0f;
constexpr float kTitlePt = 18.0f;
constexpr float kBodyPt = 14.0f;
constexpr float kMessagePt = 16.0f;

const frame_xr::ui::TtfFont& Glyphs() {
    static const frame_xr::ui::TtfFont* font = [] {
        auto* f = new frame_xr::ui::TtfFont; // never destroyed: drawn from for the whole run
        f->LoadBase64(Menu::Fonts::kSans400);
        return f;
    }();
    return *font;
}

std::string Count(int n) {
    return std::to_string(n);
}

bool Gold(const Notice& n) {
    return n.hardcore && (n.kind == Kind::Unlocked || n.kind == Kind::Progress ||
                          n.kind == Kind::Mastered);
}

// `text` cut to at most `max_lines` lines of `width` dp, the last with "..." when it does not fit.
std::vector<std::string> Lines(const Kit& kit, const std::string& text, float size, bool medium,
                               float width, int max_lines) {
    return frame_xr::ui::WrapText(
        [&](const std::string& s) { return kit.TextWidthSized(size, medium, s); }, text, width,
        max_lines);
}

void DrawLines(Kit& kit, const std::vector<std::string>& lines, float x, float y, float line_h,
               float size, bool medium, uint32_t rgb, float alpha) {
    for (std::size_t i = 0; i < lines.size(); ++i) {
        kit.TextSized(x, y + line_h * static_cast<float>(i), size, medium, rgb, lines[i], 0, alpha);
    }
}

std::string HeadingFor(const Notice& n) {
    switch (n.kind) {
    case Kind::Unlocked:
        return "Achievement Unlocked";
    case Kind::Progress:
        return "Achievement Progress";
    case Kind::GameStart:
        return "Now Playing";
    case Kind::Mastered:
        return n.hardcore ? "Game Mastered" : "Game Completed";
    case Kind::LeaderboardStarted:
        return "Leaderboard Started";
    case Kind::LeaderboardFailed:
        return "Leaderboard Failed";
    case Kind::LeaderboardSubmitted:
        return "Leaderboard Submitted";
    case Kind::Message:
        return "RetroAchievements";
    }
    return "";
}

// The card's badge, or the neutral placeholder when there is none.
void DrawBadge(Kit& kit, const Notice& n, uint32_t accent, float alpha) {
    const Rect box{20.0f, 24.0f, 20.0f + kBadge, 24.0f + kBadge};
    if (!n.badge.Empty()) {
        kit.ImageFit(n.badge.rgba.data(), n.badge.w, n.badge.h, box, 14.0f, alpha);
        return;
    }
    kit.Fill(box, 14.0f, Tok::kSurfaceContainerHighest, alpha);
    kit.Icon(box.Cx(), box.Cy(), 32.0f, Menu::Icon::kStar, true, accent, alpha);
}

} // namespace

int CardPixelsW(float px_per_dp) {
    return static_cast<int>(std::lround(kCardWidthDp * px_per_dp));
}

int CardPixelsH(float px_per_dp) {
    return static_cast<int>(std::lround(kCardHeightDp * px_per_dp));
}

std::string Printable(const std::string& text) {
    const auto& font = Glyphs();
    std::string out;
    out.reserve(text.size());
    std::size_t i = 0;
    while (i < text.size()) {
        const char32_t cp = frame_xr::ui::NextUtf8(text, i);
        out += font.HasGlyph(cp) ? frame_xr::ui::Utf8Of(cp) : frame_xr::ui::FoldedText(cp);
    }
    return out;
}

void DrawNotice(frame_xr::ui::Canvas& canvas, float px_per_dp, const Notice& n, const Frame& frame) {
    canvas.Init(CardPixelsW(px_per_dp), CardPixelsH(px_per_dp));
    canvas.Clear(frame_xr::ui::rgb(0, 0, 0, 0.0f));
    const float a = std::clamp(frame.alpha, 0.0f, 1.0f);
    if (a <= 0.0f) {
        return;
    }
    Kit kit(px_per_dp);
    kit.Begin(canvas);

    const bool gold = Gold(n);
    const uint32_t accent = gold ? kGold : Tok::kPrimary;
    const Rect card{0.0f, 0.0f, kCardWidthDp, kCardHeightDp};
    kit.Fill(card, 24.0f, Tok::kSurfaceContainerHigh, a);
    if (gold) {
        kit.Stroke(card, 24.0f, 1.5f, kGold, a);
    }

    uint32_t heading_rgb = accent;
    uint32_t title_rgb = Tok::kOnSurface;
    if (n.kind == Kind::Message) {
        heading_rgb = n.tone == Tone::Error     ? Tok::kError
                      : n.tone == Tone::Warning ? kGold
                                                : Tok::kPrimary;
        title_rgb = n.tone == Tone::Error ? Tok::kError : Tok::kOnSurface;
    }
    DrawBadge(kit, n, accent, a);

    // The heading, and the points at its right end.
    kit.TextSized(kTextX, kHeadingY, kHeadingPt, true, heading_rgb, HeadingFor(n), 0, a);
    if (n.kind == Kind::Unlocked || n.kind == Kind::GameStart || n.kind == Kind::Mastered) {
        kit.TextSized(kTextRight, kHeadingY, kHeadingPt, true, Tok::kOnSurfaceVariant,
                      Count(static_cast<int>(n.points)) + " pts", 2, a);
    }

    if (n.kind == Kind::Message) {
        // A message's text may take two lines; its description (if any) goes under them.
        DrawLines(kit, Lines(kit, Printable(n.title), kMessagePt, true, kTextW, 2), kTextX, kTitleY,
                  kBodyLineH + 2.0f, kMessagePt, true, title_rgb, a);
        if (!n.description.empty()) {
            DrawLines(kit, Lines(kit, Printable(n.description), kBodyPt, false, kTextW, 1), kTextX,
                      98.0f, kBodyLineH, kBodyPt, false, Tok::kOnSurfaceVariant, a);
        }
        return;
    }

    DrawLines(kit, Lines(kit, Printable(n.title), kTitlePt, true, kTextW, 1), kTextX, kTitleY,
              kBodyLineH, kTitlePt, true, title_rgb, a);

    switch (n.kind) {
    case Kind::Unlocked:
        DrawLines(kit, Lines(kit, Printable(n.description), kBodyPt, false, kTextW, 2), kTextX,
                  kBodyY, kBodyLineH, kBodyPt, false, Tok::kOnSurfaceVariant, a);
        break;
    case Kind::GameStart:
    case Kind::Mastered:
        DrawLines(kit,
                  {Count(n.unlocked) + " of " + Count(n.total) + " achievements"}, kTextX,
                  kBodyY, kBodyLineH, kBodyPt, false, Tok::kOnSurfaceVariant, a);
        break;
    case Kind::LeaderboardSubmitted:
        DrawLines(kit, Lines(kit, Printable(n.value), 16.0f, true, kTextW, 1), kTextX, kBodyY,
                  kBodyLineH, 16.0f, true, Tok::kOnSurface, a);
        break;
    case Kind::Progress: {
        // The bar, and beside it "12/50 · 24%": the bar gives way to a long text, and what is cut
        // is the measured text, never the percentage.
        const float fill = std::clamp(frame.fill, 0.0f, 1.0f);
        const int pct = static_cast<int>(std::lround(std::clamp(n.fraction, 0.0f, 1.0f) * 100.0f));
        const std::string pct_text = (n.value.empty() ? "" : " \xC2\xB7 ") + Count(pct) + "%";
        const float pct_w = kit.TextWidthSized(kBodyPt, true, pct_text);
        const float room = kTextW - kBarMinW - kBarGap - pct_w;
        const std::vector<std::string> value =
            n.value.empty() ? std::vector<std::string>{}
                            : Lines(kit, Printable(n.value), kBodyPt, true, room, 1);
        const std::string label = (value.empty() ? std::string() : value[0]) + pct_text;
        const float bar_w =
            std::min(kBarW, kTextW - kBarGap - kit.TextWidthSized(kBodyPt, true, label));
        kit.Fill({kBarX0, kBarY, kBarX0 + bar_w, kBarY + kBarH}, kBarH * 0.5f,
                 Tok::kSurfaceContainerHighest, a);
        if (fill > 0.0f) {
            const float w = std::max(kBarH, bar_w * fill); // round at the least
            kit.Fill({kBarX0, kBarY, kBarX0 + w, kBarY + kBarH}, kBarH * 0.5f, accent, a);
        }
        kit.TextSized(kBarX0 + bar_w + kBarGap, kLabelY, kBodyPt, true, Tok::kOnSurface, label, 0, a);
        if (!n.description.empty()) {
            DrawLines(kit, Lines(kit, Printable(n.description), kBodyPt, false, kTextW, 1), kTextX,
                      kBodyY, kBodyLineH, kBodyPt, false, Tok::kOnSurfaceVariant, a);
        }
        break;
    }
    default:
        break;
    }

    // An unlock's timer: a thin bar that runs down the time left to see it.
    if (n.kind == Kind::Unlocked && frame.time_left > 0.0f) {
        const float x1 = 24.0f + (kCardWidthDp - 48.0f) * std::clamp(frame.time_left, 0.0f, 1.0f);
        kit.Fill({24.0f, kTimerY0, std::max(x1, 24.0f + 3.0f), kTimerY1}, 1.5f, accent, a);
    }
}

} // namespace FrameXr::Achievements
