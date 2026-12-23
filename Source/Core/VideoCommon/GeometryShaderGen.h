// Copyright 2014 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <fmt/format.h>
#include <functional>

#include "Common/CommonTypes.h"

#include "VideoCommon/RenderState.h"
#include "VideoCommon/ShaderGenCommon.h"

enum class APIType;

#pragma pack(1)
struct geometry_shader_uid_data
{
  u32 NumValues() const { return sizeof(geometry_shader_uid_data); }
  bool IsPassthrough() const;

  // Bump when GS code generation logic changes to invalidate stale shader cache entries.
  // 6 bits (max 63) — widened from 5 once the VR HUD iteration pushed it past 31.
  u32 code_version : 6;
  u32 numTexGens : 4;
  u32 primitive_type : 2;
  // HUD Depth (Stereoscopic 3D) on an orthographic draw: a vertex on or past the left or right edge
  // of the view keeps its place. 0 otherwise, so the shaders without it are as they were.
  u32 hud_edge : 1;
  // Stereoscopic 3D of a 2D game (VR::Layers::SceneDepth): the shift follows the depth of the
  // scene.
  u32 scene_depth : 1;
};
#pragma pack()

using GeometryShaderUid = ShaderUid<geometry_shader_uid_data>;

ShaderCode GenerateGeometryShaderCode(APIType api_type, const ShaderHostConfig& host_config,
                                      const geometry_shader_uid_data* uid_data);
GeometryShaderUid GetGeometryShaderUid(PrimitiveType primitive_type);
void EnumerateGeometryShaderUids(const std::function<void(const GeometryShaderUid&)>& callback);

template <>
struct fmt::formatter<geometry_shader_uid_data>
{
  constexpr auto parse(format_parse_context& ctx) { return ctx.begin(); }
  template <typename FormatContext>
  auto format(const geometry_shader_uid_data& uid, FormatContext& ctx) const
  {
    return fmt::format_to(ctx.out(), "ver {}, passthrough: {}, {} tex gens, primitive type {}",
                          uid.code_version, uid.IsPassthrough(), uid.numTexGens,
                          uid.primitive_type);
  }
};
