// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// SPDX-License-Identifier: GPL-3.0-or-later

// Draws one notice of the achievement pop-up (achievement_toast.h) as a rounded card on the
// canvas (ui_canvas.h), in the menu's Material 3 colours and fonts (md3.h). Hardcore notices take
// the gold accent. Pure drawing: no clock, no emulator state.

#pragma once

#include <string>

#include "VideoCommon/VR/FrameUI/achievement_toast.h"
#include "VideoCommon/VR/FrameUI/ui_canvas.h"

namespace FrameXr::Achievements {

/// The card in dp: 360 wide, 112 high.
constexpr float kCardWidthDp = 360.0f;
constexpr float kCardHeightDp = 112.0f;
constexpr float kCardAspect = kCardWidthDp / kCardHeightDp;

/// The card's canvas size in pixels at `px_per_dp`.
int CardPixelsW(float px_per_dp);
int CardPixelsH(float px_per_dp);

/// What changes from frame to frame: how far the card is shown (alpha), the progress bar's fill
/// (Progress), the timer bar's length (Unlocked, 1 full .. 0 empty).
struct Frame {
    float alpha = 1.0f;
    float fill = 0.0f;
    float time_left = 1.0f;
};

/// Clears `canvas` (sized by CardPixelsW/H) and draws `notice` on it, transparent around the
/// card. Text the font has no glyph for is folded to plain characters (FoldedText, ui_ttf.h).
void DrawNotice(frame_xr::ui::Canvas& canvas, float px_per_dp, const Notice& notice,
                const Frame& frame);

/// `text` with every character the notice font cannot draw replaced by what FoldedText gives
/// for it (an accent to its base letter, otherwise "?"). Characters the font has are kept.
std::string Printable(const std::string& text);

} // namespace FrameXr::Achievements
