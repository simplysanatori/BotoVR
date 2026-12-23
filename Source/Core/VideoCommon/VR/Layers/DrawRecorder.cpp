// SPDX-FileCopyrightText: 2026 Boto VR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "VideoCommon/VR/Layers/DrawRecorder.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string>

#include <fmt/format.h>

#include "Common/IOFile.h"
#include "Common/StringUtil.h"
#include "Common/Timer.h"

#include "VideoCommon/BPMemory.h"
#include "VideoCommon/DrawDepth.h"
#include "VideoCommon/XFMemory.h"

namespace VR::Layers
{
std::optional<DrawExtent> MeasureDraw(const DrawDepthSource& depth)
{
  const DrawViewBounds& bounds = depth.GetViewBounds();
  if (!bounds.valid || bounds.points.empty())
    return std::nullopt;
  const auto& p = xfmem.projection.rawProjection;
  const bool perspective = xfmem.projection.type == ProjectionType::Perspective;
  const Viewport& vp = xfmem.viewport;
  DrawExtent out;
  out.rect = {1.0e9f, 1.0e9f, -1.0e9f, -1.0e9f};
  bool any = false;
  for (const auto& v : bounds.points)
  {
    float x, y, z;
    if (perspective)
    {
      const float w = -v[2];
      if (w <= 1.0e-4f)
        continue;
      x = (p[0] * v[0] + p[1] * v[2]) / w;
      y = (p[2] * v[1] + p[3] * v[2]) / w;
      z = (p[4] * v[2] + p[5]) / w;
    }
    else
    {
      x = p[0] * v[0] + p[1];
      y = p[2] * v[1] + p[3];
      z = p[4] * v[2] + p[5];
    }
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z))
      continue;
    any = true;
    const float sx = vp.xOrig - static_cast<float>(bpmem.scissorOffset.x << 1) + x * vp.wd;
    const float sy = vp.yOrig - static_cast<float>(bpmem.scissorOffset.y << 1) + y * vp.ht;
    // GX clip z is -w (near) .. 0 (far); the depth range of the viewport is applied after it.
    const float sz = (vp.farZ + z * vp.zRange) / 16777215.0f;
    out.rect = {std::min(out.rect[0], sx), std::min(out.rect[1], sy), std::max(out.rect[2], sx),
                std::max(out.rect[3], sy)};
    out.z_min = std::min(out.z_min, sz);
    out.z_max = std::max(out.z_max, sz);
  }
  if (!any)
    return std::nullopt;
  return out;
}

namespace
{
struct Recorder
{
  std::string folder;
  u32 every = 0;
  u32 frame = 0;
  u32 last_index = 0;
  bool on = false;
  File::IOFile file;
  Recorder()
  {
    const char* const env = std::getenv("BOTOVR_DRAW_RECORD");
    if (!env)
      return;
    const std::string text = env;
    const std::size_t colon = text.rfind(':');
    if (colon == std::string::npos || !TryParse(text.substr(colon + 1), &every))
      every = 0;
    folder = text.substr(0, colon);
  }
};
Recorder& Get()
{
  static Recorder recorder;
  return recorder;
}
}  // namespace

bool IsRecordingDraws()
{
  return Get().every != 0;
}

void RecordDraw(u32 index, const DrawDepthSource& depth, u32 vertices, u64 texture, bool efb_copy,
                bool offscreen)
{
  Recorder& r = Get();
  if (index <= r.last_index)
  {
    ++r.frame;
    r.on = r.frame % r.every == 0;
    r.file.Close();
    if (r.on)
    {
      r.file.Open(fmt::format("{}/{:06}-{}.txt", r.folder, r.frame, Common::Timer::NowMs()), "w");
    }
  }
  r.last_index = index;
  if (!r.on || !r.file)
    return;
  const auto e = MeasureDraw(depth);
  const DrawExtent x = e.value_or(DrawExtent{});
  const auto& p = xfmem.projection.rawProjection;
  r.file.WriteString(fmt::format(
      "{} {} rect {:.0f} {:.0f} {:.0f} {:.0f} z {:.5f} {:.5f} v {} tex {:016x} blend {} {}/{} zt "
      "{} "
      "zf {} zw {} mtx {} copy {} off {} fov {:.1f} w {:.1f} {:.1f}\n",
      index, xfmem.projection.type == ProjectionType::Perspective ? "P" : "O", x.rect[0], x.rect[1],
      x.rect[2], x.rect[3], x.z_min, x.z_max, vertices, texture,
      bpmem.blendmode.blend_enable.Value(), static_cast<u32>(bpmem.blendmode.src_factor.Value()),
      static_cast<u32>(bpmem.blendmode.dst_factor.Value()), bpmem.zmode.test_enable.Value(),
      static_cast<u32>(bpmem.zmode.func.Value()), bpmem.zmode.update_enable.Value(),
      depth.HasPerVertexMatrix(), efb_copy, offscreen,
      xfmem.projection.type == ProjectionType::Perspective ?
          2 * std::atan(1.0f / p[2]) * 180.0f / 3.14159265f :
          0.0f,
      depth.Get().min, depth.Get().max));
}
}  // namespace VR::Layers
