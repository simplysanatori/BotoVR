// Copyright 2026 AzaharFrame contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "Common/CommonTypes.h"
#include "VideoCommon/VR/FrameUI/layer_slots.h"

namespace LS = FrameXr::LayerSlots;
using G = LS::Group;

namespace
{
struct Quad
{
  std::string name;
  float size = 1.0f;
};
using Quads = std::vector<std::pair<G, std::string>>;

std::string Frame(LS::Map<Quad>* map, const Quads& quads, std::size_t most = 32)
{
  map->Begin(1);
  for (const auto& [group, name] : quads)
    map->Add(group, static_cast<u64>(name[0]), static_cast<s32>(name.size()), 1, Quad{name});
  std::vector<LS::Map<Quad>::Out> out;
  map->End(most, out, [](Quad& quad) { quad.size *= LS::kCollapse; });
  std::string names;
  for (const auto& quad : out)
    names += (names.empty() ? "" : " ") + quad.quad.name + (quad.present ? "" : "_");
  return names;
}
}  // namespace

TEST(VRLayerSlots, AQuadThatGoesKeepsItsPlace)
{
  LS::Map<Quad> map;
  EXPECT_EQ(Frame(&map, {{G::Ui, "stats"}, {G::Toast, "toast"}, {G::Top, "beam"}}),
            "stats toast beam");
  EXPECT_EQ(Frame(&map, {{G::Ui, "stats"}, {G::Top, "beam"}}), "stats toast_ beam");
}

// The XR Elite draws a quad that is shrunk to nothing as one that fills the view, and stops with
// more than 8 layers and its passthrough.
TEST(VRLayerSlots, TheXREliteGetsNoShrunkQuads)
{
  EXPECT_FALSE(LS::KeepAbsentSlotsFor("VIVE WAVE 0.0.1"));
  EXPECT_TRUE(LS::KeepAbsentSlotsFor("SteamVR/OpenXR"));

  LS::Map<Quad> map;
  map.SetKeepAbsent(false);
  EXPECT_EQ(Frame(&map, {{G::Ui, "menu"}, {G::Top, "beam"}, {G::Top, "dot"}}), "menu beam dot");
  EXPECT_EQ(Frame(&map, {{G::Ui, "menu"}}), "menu");
  // Too many: a toast goes before the menu, the beam and the dot do.
  EXPECT_EQ(
      Frame(&map, {{G::Ui, "menu"}, {G::Toast, "toast"}, {G::Top, "beam"}, {G::Top, "dot"}}, 3),
      "menu beam dot");

  EXPECT_EQ(LS::PassthroughLayerLimitFor("VIVE WAVE 0.0.1", true, 16), 8u);
  EXPECT_EQ(LS::PassthroughLayerLimitFor("VIVE WAVE 0.0.1", false, 16), 16u);
  EXPECT_EQ(LS::PassthroughLayerLimitFor("SteamVR/OpenXR", true, 16), 16u);
}
