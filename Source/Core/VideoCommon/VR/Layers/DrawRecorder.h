// SPDX-FileCopyrightText: 2026 Boto VR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <optional>

#include "Common/CommonTypes.h"

class DrawDepthSource;

namespace VR::Layers
{
// Where a draw lands, from a sample of its vertices: EFB pixels, and the game's depth (0 near .. 1
// far, as the depth buffer gets it).
struct DrawExtent
{
  std::array<float, 4> rect{};  // left, top, right, bottom
  float z_min = 1.0f;
  float z_max = 0.0f;
};
std::optional<DrawExtent> MeasureDraw(const DrawDepthSource& depth);

// Developer tool: BOTOVR_DRAW_RECORD=FOLDER:N writes every draw of each N-th frame to a file.
bool IsRecordingDraws();
void RecordDraw(u32 index, const DrawDepthSource& depth, u32 vertices, u64 texture, bool efb_copy,
                bool offscreen);
}  // namespace VR::Layers
