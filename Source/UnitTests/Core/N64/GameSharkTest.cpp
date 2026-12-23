// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "Common/IniFile.h"
#include "Core/ActionReplay.h"
#include "Core/N64/GameShark.h"

using ActionReplay::ARCode;
using ActionReplay::AREntry;
using Lines = std::vector<std::string>;

namespace
{
std::optional<size_t> Parse(const Lines& lines, ARCode* code = nullptr)
{
  ARCode own;
  return GameShark::ParseLines(lines, code ? code : &own);
}
}  // namespace

TEST(GameShark, Lines)
{
  ARCode code;
  EXPECT_FALSE(Parse({"801dae8b 0002", "", "  81000010 FFFF  ", "D0000020 0010", "a0000000 0001",
                      "50000A02 0001", "80000030 0063", "F1000040 2400"},
                     &code));
  EXPECT_EQ(code.ops, (std::vector<AREntry>{{0x801DAE8B, 2},
                                            {0x81000010, 0xFFFF},
                                            {0xD0000020, 0x10},
                                            {0xA0000000, 1},
                                            {0x50000A02, 1},
                                            {0x80000030, 0x63},
                                            {0xF1000040, 0x2400}}));
  EXPECT_EQ(GameShark::SerializeLine(code, 0), "801DAE8B 0002");
  EXPECT_FALSE(Parse({}, &code));
  EXPECT_TRUE(code.ops.empty());
}

TEST(GameShark, RefusedLines)
{
  for (const char* const line : {
           "801DAE8B",
           "801DAE8B 002",
           "801DAE8B 00002",
           "801DAE8B 00000002",  // an AR code's
           "801DAE8B  0002",
           "801DAE8B-0002",
           "801DAE8G 0002",
           "+01DAE8B 0002",
           "801DAE8B 0x02",
           "801DAE8B 0002 0003",
           "80800000 0002",  // past the memory
           "81000011 0002",  // two bytes at an odd address
           "88000010 0002",  // these wait for the GameShark's button
           "D8000010 0002",
           "DE000400 0000",
           "00000000 0000",
           "50000002 0000",  // no times
           "50000A02 ????",
           "801DAE8B ???? 0001",
           "801DAE8B ???? 0001:\"One",
           "801DAE8B ???? 0001:\"One\" 0002:\"Two\"",
           "801DAE8B ???? 0001:\"One\",",
           "801DAE8B 0001 0001:\"One\"",
       })
  {
    EXPECT_EQ(Parse({"80000000 0001", line}), 1u) << line;
  }
  // The 50 line is the wrong one: nothing after it, or nothing that it can repeat.
  EXPECT_EQ(Parse({"80000000 0001", "50000A02 0001"}), 1u);
  EXPECT_EQ(Parse({"50000A02 0001", "", "D0000000 0001", "80000000 0001"}), 0u);
  // A value to pick with nothing to pick from, and two lists.
  EXPECT_EQ(Parse({"80000000 0001", "80000001 ????"}), 1u);
  EXPECT_EQ(Parse({"80000000 ???? 0001:\"A\"", "80000001 ???? 0001:\"A\""}), 1u);
}

TEST(GameShark, Choices)
{
  ARCode code;
  ASSERT_FALSE(Parse({"8013CD0D ????", "D0000000 0001",
                      "8013CD0E ???? 0001:\"1 Lap, or #1\", 00ff:\"Never Ending: Laps\""},
                     &code));
  ASSERT_EQ(code.choices.size(), 2u);
  EXPECT_EQ(code.choices[0].name, "1 Lap, or #1");
  EXPECT_EQ(code.choices[1].value, 0xFFu);
  EXPECT_EQ(GameShark::GetChoice(code), 0u);
  EXPECT_EQ(code.ops[0].value, 1u);
  GameShark::SetChoice(&code, 1);
  EXPECT_EQ(GameShark::GetChoice(code), 1u);
  EXPECT_EQ(code.ops[0].value, 0xFFu);
  EXPECT_EQ(code.ops[1].value, 1u);
  EXPECT_EQ(code.ops[2].value, 0xFFu);
  GameShark::SetChoice(&code, 2);
  EXPECT_EQ(GameShark::GetChoice(code), 1u);

  // What is written is read as the same.
  Lines lines;
  for (size_t i = 0; i < code.ops.size(); ++i)
    lines.push_back(GameShark::SerializeLine(code, i));
  EXPECT_EQ(lines[2], "8013CD0E ????");
  ARCode again;
  ASSERT_FALSE(Parse(lines, &again));
  EXPECT_EQ(again.choices, code.choices);
}

TEST(GameShark, Files)
{
  std::vector<ARCode> codes(2);
  codes[0].name = "Subscreen Delay Fix";
  codes[0].enabled = codes[0].user_defined = true;
  codes[1].name = "Laps #2";
  codes[1].user_defined = true;
  ASSERT_FALSE(Parse({"801DAE8B 0002"}, &codes[0]));
  ASSERT_FALSE(Parse({"8013CD0E ???? 0001:\"#1\",0002:\"#2\""}, &codes[1]));
  GameShark::SetChoice(&codes[1], 1);

  Common::IniFile ini;
  ini.GetOrCreateSection("Core")->Set("Other", "Kept");
  GameShark::SaveCodes(&ini, codes);
  for (int i = 0; i < 2; ++i)
  {
    const std::vector<ARCode> read = GameShark::LoadCodes({}, ini);
    ASSERT_EQ(read.size(), 2u);
    EXPECT_EQ(read[0].name, codes[0].name);
    EXPECT_EQ(read[0].ops, codes[0].ops);
    EXPECT_TRUE(read[0].enabled);
    EXPECT_TRUE(read[0].user_defined);
    EXPECT_EQ(read[1].name, codes[1].name);
    EXPECT_FALSE(read[1].enabled);
    EXPECT_EQ(read[1].choices, codes[1].choices);
    EXPECT_EQ(read[1].ops[0].value, 2u);
    ini = {};
    GameShark::SaveCodes(&ini, read);
  }
  // A GameCube game's codes are others.
  EXPECT_TRUE(ActionReplay::LoadCodes({}, ini).empty());
}
