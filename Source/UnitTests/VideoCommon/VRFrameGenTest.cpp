// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// SPDX-License-Identifier: GPL-3.0-or-later

#include <cstdio>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "Common/FileUtil.h"
#include "VideoCommon/VR/FrameGen.h"
#include "VideoCommon/VR/LSFG/lsfg.h"

using namespace VR::FrameGen;

namespace
{
constexpr int64_t MS = 1'000'000;

// What a game at `fps` gets per frame, after the rate has settled.
std::vector<int> Counts(int mode, double fps, float hz, int frames = 40)
{
  Pacer pacer;
  std::vector<int> counts;
  const int64_t step = static_cast<int64_t>(1.0e9 / fps);
  for (int i = 1; i <= frames; ++i)
  {
    const int count = pacer.OnGameFrame(i * step, mode, hz);
    if (i > frames / 2)
      counts.push_back(count);
  }
  return counts;
}

int Sum(const std::vector<int>& v)
{
  int s = 0;
  for (int x : v)
    s += x;
  return s;
}
}  // namespace

TEST(VRFrameGen, Modes)
{
  EXPECT_FALSE(Enabled(0));
  EXPECT_TRUE(Enabled(1));
  EXPECT_TRUE(Enabled(5));
  EXPECT_FALSE(Enabled(6));
  EXPECT_EQ(FixedMultiplier(1), 2);
  EXPECT_EQ(FixedMultiplier(2), 3);
  EXPECT_EQ(FixedMultiplier(3), 1);
  EXPECT_EQ(TargetFps(3), 60);
  EXPECT_EQ(TargetFps(4), 90);
  EXPECT_EQ(TargetFps(5), 120);
  EXPECT_EQ(TargetFps(1), 0);
  EXPECT_EQ(MostGenerations(0), 0);
  EXPECT_EQ(MostGenerations(1), 1);
  EXPECT_EQ(MostGenerations(2), 2);
  EXPECT_EQ(MostGenerations(5), 3);
  EXPECT_FLOAT_EQ(FlowScale(10), 0.25f);
  EXPECT_FLOAT_EQ(FlowScale(50), 0.5f);
  EXPECT_FLOAT_EQ(FlowScale(200), 1.0f);
}

TEST(VRFrameGen, OffMakesNone)
{
  EXPECT_EQ(Sum(Counts(0, 30.0, 120.0f)), 0);
}

TEST(VRFrameGen, TwiceAThirtyGame)
{
  for (int count : Counts(1, 30.0, 120.0f))
    EXPECT_EQ(count, 1);
}

TEST(VRFrameGen, ThriceAThirtyGame)
{
  for (int count : Counts(2, 30.0, 120.0f))
    EXPECT_EQ(count, 2);
}

TEST(VRFrameGen, NeverPastTheRefreshRate)
{
  // 60 at 2x on 90 Hz makes 90: one in-between frame every other game frame.
  const std::vector<int> counts = Counts(1, 60.0, 90.0f);
  EXPECT_EQ(Sum(counts), static_cast<int>(counts.size()) / 2);
  // 60 at 2x on 60 Hz: nothing to add.
  EXPECT_EQ(Sum(Counts(1, 60.0, 60.0f)), 0);
}

TEST(VRFrameGen, Targets)
{
  for (int count : Counts(5, 30.0, 120.0f))
    EXPECT_EQ(count, 3);
  for (int count : Counts(3, 30.0, 120.0f))
    EXPECT_EQ(count, 1);
  // Target 120 on a 90 Hz headset is 90.
  for (int count : Counts(5, 30.0, 90.0f))
    EXPECT_EQ(count, 2);
  // Target 60 for a 60 FPS game: none.
  EXPECT_EQ(Sum(Counts(3, 60.0, 120.0f)), 0);
}

TEST(VRFrameGen, SlotsInOrderThenTheGameFrame)
{
  SlotPicker picker;
  picker.Start(0, 3, 32 * MS);
  EXPECT_EQ(picker.Pick(0), 0);
  EXPECT_EQ(picker.Pick(8 * MS), 1);
  EXPECT_EQ(picker.Pick(16 * MS), 2);
  EXPECT_EQ(picker.Pick(24 * MS), 3);
  EXPECT_EQ(picker.Pick(31 * MS), 3);
  // Never back.
  EXPECT_EQ(picker.Pick(1 * MS), 3);
  // Late: the game's own picture.
  EXPECT_EQ(picker.Pick(200 * MS), 3);
}

TEST(VRFrameGen, NoInBetweenFramesShowsTheGameFrame)
{
  SlotPicker picker;
  picker.Start(0, 0, 16 * MS);
  EXPECT_EQ(picker.Pick(0), 0);
  EXPECT_EQ(picker.Pick(8 * MS), 0);
}

TEST(VRFrameGen, CandidatePaths)
{
  const std::vector<std::string> paths =
      CandidatePaths("/u/", "/h", "/env/Lossless.dll", {"/mnt/lib", "/h/.local/share/Steam"});
  ASSERT_GE(paths.size(), 5u);
  EXPECT_EQ(paths[0], "/env/Lossless.dll");
  EXPECT_EQ(paths[1], "/u/lsfg/Lossless.dll");
  EXPECT_EQ(paths[2], "/mnt/lib/steamapps/common/Lossless Scaling/Lossless.dll");
  EXPECT_EQ(paths[3], "/h/.local/share/Steam/steamapps/common/Lossless Scaling/Lossless.dll");
  // The Steam folder from the library list is there once.
  int count = 0;
  for (const std::string& p : paths)
    count += p == paths[3];
  EXPECT_EQ(count, 1);
  EXPECT_EQ(ImportedPath("/u"), "/u/lsfg/Lossless.dll");
  EXPECT_EQ(ImportedPath(""), "");
}

TEST(VRFrameGen, LibraryFolders)
{
  const std::string vdf = "\"libraryfolders\"\n{\n\t\"0\"\n\t{\n\t\t\"path\"\t\t\"/home/me/.local/"
                          "share/Steam\"\n\t\t\"label\"\t\t\"\"\n\t}\n\t\"1\"\n\t{\n\t\t\"path\"\t\t"
                          "\"/run/media/sd card/SteamLibrary\"\n\t}\n\t\"2\"\n\t{\n\t\t\"path\"\t\t"
                          "\"C:\\\\Games\\\\Steam\"\n\t}\n}\n";
  const std::vector<std::string> libraries = ParseLibraryFolders(vdf);
  ASSERT_EQ(libraries.size(), 3u);
  EXPECT_EQ(libraries[0], "/home/me/.local/share/Steam");
  EXPECT_EQ(libraries[1], "/run/media/sd card/SteamLibrary");
  EXPECT_EQ(libraries[2], "C:\\Games\\Steam");
  EXPECT_TRUE(ParseLibraryFolders("").empty());
  EXPECT_TRUE(ParseLibraryFolders("\"path\"").empty());
}

TEST(VRFrameGen, OnlyLosslessScalingsDll)
{
  const std::string dir = File::CreateTempDir();
  ASSERT_FALSE(dir.empty());
  EXPECT_EQ(lsfg_dll_validate((dir + "/none.dll").c_str()), LSFG_NOT_INSTALLED);

  const std::string text = dir + "/text.dll";
  ASSERT_TRUE(File::WriteStringToFile(text, "not a Windows DLL at all"));
  EXPECT_EQ(lsfg_dll_validate(text.c_str()), LSFG_NOT_PE);

  // A PE header with no resources: not Lossless Scaling's.
  std::string pe(512, '\0');
  pe[0] = 'M';
  pe[1] = 'Z';
  pe[0x3c] = 0x40;
  pe[0x40] = 'P';
  pe[0x41] = 'E';
  pe[0x58] = 0x0b;  // PE32+
  pe[0x59] = 0x02;
  const std::string empty_pe = dir + "/empty.dll";
  ASSERT_TRUE(File::WriteStringToFile(empty_pe, pe));
  EXPECT_EQ(lsfg_dll_validate(empty_pe.c_str()), LSFG_MISSING_SHADERS);

  lsfg_modules mods;
  EXPECT_NE(lsfg_dll_load(empty_pe.c_str(), &mods), LSFG_OK);
  EXPECT_EQ(mods.n, 0);
  File::DeleteDirRecursively(dir);
}
