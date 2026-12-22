// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// VR profiles store the family signatures of vertex shaders. These are the values from before
// Dolphin packed vertex_shader_uid_data into 28 bytes: they must not change.

#include <gtest/gtest.h>

#include "VideoCommon/ConstantManager.h"
#include "VideoCommon/NativeVertexFormat.h"
#include "VideoCommon/ShaderHunter.h"
#include "VideoCommon/VertexShaderGen.h"
#include "VideoCommon/XFMemory.h"

namespace
{
u64 Signature(const VertexShaderUid& uid)
{
  return ShaderHunter::ComputeFamilySignature(ShaderHunter::ShaderType::Vertex,
                                              reinterpret_cast<const u8*>(uid.GetUidData()),
                                              sizeof(vertex_shader_uid_data));
}
}  // namespace

TEST(ShaderFamilySignature, RegularTexgens)
{
  VertexShaderUid uid;
  vertex_shader_uid_data& data = *uid.GetUidData();
  data.components = VB_HAS_POSMTXIDX | VB_HAS_NORMAL | VB_HAS_COL0 | VB_HAS_TEXMTXIDX1;
  data.numTexGens = 2;
  data.numColorChans = 1;
  data.dualTexTrans_enabled = 1;
  data.texGenInfo[0].texcoord_elem_count = 2;
  data.texGenInfo[0].sourcerow = SourceRow::Tex0;
  data.texGenInfo[0].is_regular_texgen = true;
  data.texGenInfo[0].regular.postmtx_index = 61;
  data.texGenInfo[0].regular.postmtx_normalize = 1;
  data.texGenInfo[1].texcoord_elem_count = 2;
  data.texGenInfo[1].inputform = TexInputForm::ABC1;
  data.texGenInfo[1].sourcerow = SourceRow::Geom;
  data.texGenInfo[1].is_regular_texgen = true;
  data.texGenInfo[1].regular.postmtx_index = 3;
  data.texGenInfo[1].regular.projection = TexSize::STQ;
  data.lighting.matsource = 1;
  data.lighting.enablelighting = 2;
  data.lighting.ambsource = 1;
  data.lighting.diffusefunc = 3;
  data.lighting.attnfunc = 2;
  EXPECT_EQ(Signature(uid), 783624419311921777ull);

  // Neither is part of the family.
  data.code_version = 63;
  data.lighting.light_mask = 0xff;
  EXPECT_EQ(Signature(uid), 783624419311921777ull);
}

TEST(ShaderFamilySignature, EmbossAndColorTexgens)
{
  VertexShaderUid uid;
  vertex_shader_uid_data& data = *uid.GetUidData();
  data.components = VB_HAS_NORMAL | VB_HAS_TANGENT | VB_HAS_BINORMAL | VB_HAS_COL0 | VB_HAS_COL1;
  data.numTexGens = 3;
  data.numColorChans = 2;
  data.texGenInfo[0].texcoord_elem_count = 2;
  data.texGenInfo[0].sourcerow = SourceRow::Tex0;
  data.texGenInfo[0].is_regular_texgen = true;
  data.texGenInfo[1].sourcerow = SourceRow::Tex0;
  data.texGenInfo[1].other.texgentype = TexGenType::EmbossMap;
  data.texGenInfo[1].other.emboss_lightshift = 5;
  data.texGenInfo[2].sourcerow = SourceRow::Colors;
  data.texGenInfo[2].other.texgentype = TexGenType::Color1;
  EXPECT_EQ(Signature(uid), 13814218387312786403ull);
}

TEST(ShaderFamilySignature, LinesAndPointsExpandedInTheVertexShader)
{
  VertexShaderUid uid;
  vertex_shader_uid_data& data = *uid.GetUidData();
  data.components = VB_HAS_COL0;
  data.numTexGens = 1;
  data.numColorChans = 1;
  data.position_has_3_elems = 1;
  data.vs_expand = VSExpand::Line;
  data.texGenInfo[0].texcoord_elem_count = 2;
  data.texGenInfo[0].sourcerow = SourceRow::Tex0;
  data.texGenInfo[0].is_regular_texgen = true;
  data.texGenInfo[0].regular.projection = TexSize::STQ;
  data.texGenInfo[2].texcoord_elem_count = 3;
  EXPECT_EQ(Signature(uid), 16050893061626285352ull);
}
