// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/N64/GameShark.h"

#include <algorithm>
#include <cstddef>
#include <string_view>

#include <fmt/format.h>

#include "Common/Contains.h"
#include "Common/FileUtil.h"
#include "Common/IniFile.h"
#include "Common/MsgHandler.h"
#include "Common/StringUtil.h"

#include "Core/CheatCodes.h"
#include "Core/ConfigManager.h"
#include "Core/GameMods/N64Codes.h"

namespace GameShark
{
using ActionReplay::ARChoice;
using ActionReplay::ARCode;
using ActionReplay::AREntry;

namespace
{
constexpr const char* SECTION = "GameShark";
// "0002 $Name": the value that was picked.
constexpr const char* VALUES_SECTION = "GameShark_Values";
constexpr std::string_view PICKED = "????";
constexpr u32 MEMORY_SIZE = 0x800000;  // with the Expansion Pak

struct Line
{
  AREntry op;
  bool picked = false;
  std::vector<ARChoice> choices;
};

std::optional<u32> ParseHex(std::string_view text, size_t digits)
{
  if (text.size() != digits || !std::ranges::all_of(text, Common::IsXDigit))
    return std::nullopt;
  u32 value = 0;
  return TryParse(std::string(text), &value, 16) ? std::optional(value) : std::nullopt;
}

bool IsRepeat(const AREntry& op)
{
  return op.cmd_addr >> 16 == 0x5000;
}

bool IsWrite(const AREntry& op)
{
  switch (op.cmd_addr >> 24)
  {
  case 0x80:  // a byte
  case 0x81:  // two
  case 0xA0:  // the same past the cache, which there is none of here
  case 0xA1:
  case 0xF0:  // once, as the game starts
  case 0xF1:
    return true;
  default:
    return false;
  }
}

bool IsCondition(const AREntry& op)
{
  return op.cmd_addr >> 24 >= 0xD0 && op.cmd_addr >> 24 <= 0xD3;
}

// Not in here: 88, 89, A8, A9 and D8 to DB, which wait for the GameShark's button, and what only
// set the device itself up (DE, EE, FF).
bool IsValid(const AREntry& op)
{
  if (IsRepeat(op))
    return (op.cmd_addr & 0xFF00) != 0;
  if (!IsWrite(op) && !IsCondition(op))
    return false;
  const u32 address = op.cmd_addr & 0xFFFFFF;
  // 81, A1, F1, D1 and D3 are for two bytes, and the console has none at an odd address.
  const bool two = (op.cmd_addr >> 24 & 1) != 0;
  return address < MEMORY_SIZE && !(two && (address & 1) != 0);
}

// 0001:"One",0002:"Two, too"
std::optional<std::vector<ARChoice>> ParseChoices(std::string_view text)
{
  std::vector<ARChoice> choices;
  while (true)
  {
    const size_t end = text.size() > 6 ? text.find('"', 6) : text.npos;
    const auto value = ParseHex(text.substr(0, 4), 4);
    if (end == text.npos || !value || text.substr(4, 2) != ":\"")
      return std::nullopt;
    choices.push_back({*value, std::string(text.substr(6, end - 6))});
    text = StripWhitespace(text.substr(end + 1));
    if (text.empty())
      return choices;
    if (text[0] != ',')
      return std::nullopt;
    text = StripWhitespace(text.substr(1));
  }
}

std::optional<Line> ParseLine(std::string_view text)
{
  if (text.size() < 13 || text[8] != ' ')
    return std::nullopt;
  const auto address = ParseHex(text.substr(0, 8), 8);
  if (!address)
    return std::nullopt;

  Line line;
  line.op.cmd_addr = *address;
  const std::string_view rest = StripWhitespace(text.substr(13));
  if (text.substr(9, 4) == PICKED)
  {
    line.picked = true;
    if (!rest.empty())
    {
      auto choices = ParseChoices(rest);
      if (!choices)
        return std::nullopt;
      line.choices = std::move(*choices);
    }
  }
  else
  {
    const auto value = ParseHex(text.substr(9, 4), 4);
    if (!value || !rest.empty())
      return std::nullopt;
    line.op.value = *value;
  }
  if (!IsValid(line.op) || (line.picked && IsRepeat(line.op)))
    return std::nullopt;
  return line;
}
}  // namespace

std::optional<size_t> ParseLines(std::span<const std::string> lines, ARCode* code)
{
  code->ops.clear();
  code->choices.clear();
  code->choice_lines.clear();

  std::optional<size_t> repeat, first_picked;
  for (size_t i = 0; i < lines.size(); ++i)
  {
    const std::string_view text = StripWhitespace(lines[i]);
    if (text.empty())
      continue;
    std::optional<Line> line = ParseLine(text);
    if (!line || (!line->choices.empty() && !code->choices.empty()))
      return i;
    // 50 is how often, and how far apart, the line after it writes.
    if (repeat && !IsWrite(line->op))
      return repeat;
    repeat = IsRepeat(line->op) ? std::optional(i) : std::nullopt;
    if (line->picked)
    {
      if (!first_picked)
        first_picked = i;
      code->choice_lines.push_back(code->ops.size());
    }
    if (!line->choices.empty())
      code->choices = std::move(line->choices);
    code->ops.push_back(line->op);
  }
  if (repeat)
    return repeat;
  if (first_picked && code->choices.empty())
    return first_picked;
  SetChoice(code, 0);
  return std::nullopt;
}

std::string SerializeLine(const ARCode& code, size_t line)
{
  const AREntry& op = code.ops[line];
  if (!Common::Contains(code.choice_lines, line))
    return fmt::format("{:08X} {:04X}", op.cmd_addr, op.value);
  std::string text = fmt::format("{:08X} {}", op.cmd_addr, PICKED);
  // The first of them has the list.
  if (line == code.choice_lines.front())
  {
    char before = ' ';
    for (const ARChoice& choice : code.choices)
    {
      text += fmt::format("{}{:04X}:\"{}\"", before, choice.value, choice.name);
      before = ',';
    }
  }
  return text;
}

size_t GetChoice(const ARCode& code)
{
  if (code.choice_lines.empty())
    return 0;
  const auto it =
      std::ranges::find(code.choices, code.ops[code.choice_lines[0]].value, &ARChoice::value);
  return it == code.choices.end() ? 0 : static_cast<size_t>(it - code.choices.begin());
}

void SetChoice(ARCode* code, size_t choice)
{
  if (choice >= code->choices.size())
    return;
  for (const size_t line : code->choice_lines)
    code->ops[line].value = code->choices[choice].value;
}

std::vector<ARCode> LoadCodes(const Common::IniFile& global_ini, const Common::IniFile& local_ini,
                              std::vector<ARCode> listed)
{
  std::vector<ARCode> codes = std::move(listed);
  auto num_listed = static_cast<std::ptrdiff_t>(codes.size());
  for (const Common::IniFile* ini : {&global_ini, &local_ini})
  {
    std::vector<std::string> lines;
    // With what is after a #: a value's name can have one.
    ini->GetLines(SECTION, &lines, false);
    std::erase_if(lines, [](const std::string& line) { return line.starts_with('#'); });
    for (size_t i = 0; i < lines.size();)
    {
      // Up to the next name.
      const auto start = lines.begin() + i;
      const auto end = std::find_if(start + 1, lines.end(),
                                    [](const std::string& line) { return line.starts_with('$'); });
      i = static_cast<size_t>(end - lines.begin());
      if (!start->starts_with('$'))
        continue;
      ARCode code;
      code.name = start->substr(1);
      code.user_defined = ini == &local_ini;
      const std::span<std::string> rest(start + 1, end);
      while (const auto bad = ParseLines(rest, &code))
      {
        PanicAlertFmtT("GameShark Error: invalid GameShark code line: {0}", rest[*bad]);
        rest[*bad].clear();
      }
      if (code.ops.empty())
        continue;
      const auto listed_end = codes.begin() + num_listed;
      if (const auto it = std::ranges::find(codes.begin(), listed_end, code.name, &ARCode::name);
          it != listed_end)
      {
        codes.erase(it);
        --num_listed;
      }
      codes.push_back(std::move(code));
    }

    ReadEnabledAndDisabled(*ini, SECTION, &codes);
    lines.clear();
    ini->GetLines(VALUES_SECTION, &lines, false);
    for (const std::string& line : lines)
    {
      const auto value = ParseHex(std::string_view(line).substr(0, 4), 4);
      if (!value || line.size() < 6 || line.substr(4, 2) != " $")
        continue;
      for (ARCode& code : codes)
      {
        const auto it = std::ranges::find(code.choices, *value, &ARChoice::value);
        if (code.name == std::string_view(line).substr(6) && it != code.choices.end())
          SetChoice(&code, static_cast<size_t>(it - code.choices.begin()));
      }
    }

    if (ini == &global_ini)
    {
      for (ARCode& code : codes)
        code.default_enabled = code.enabled;
    }
  }
  std::rotate(codes.begin(), codes.begin() + num_listed, codes.end());
  return codes;
}

void SaveCodes(Common::IniFile* local_ini, std::span<const ARCode> codes)
{
  std::vector<std::string> lines, enabled, disabled, values;
  for (const ARCode& code : codes)
  {
    if (code.enabled != code.default_enabled)
      (code.enabled ? enabled : disabled).push_back('$' + code.name);
    // A listed code has its first value without a line here.
    if (const size_t choice = GetChoice(code);
        choice != 0 || (code.user_defined && !code.choices.empty()))
    {
      values.push_back(fmt::format("{:04X} ${}", code.choices[choice].value, code.name));
    }
    if (!code.user_defined)
      continue;
    lines.push_back('$' + code.name);
    for (size_t i = 0; i < code.ops.size(); ++i)
      lines.push_back(SerializeLine(code, i));
  }
  local_ini->SetLines(std::string(SECTION) + "_Enabled", enabled);
  local_ini->SetLines(std::string(SECTION) + "_Disabled", disabled);
  local_ini->SetLines(VALUES_SECTION, values);
  local_ini->SetLines(SECTION, lines);
}

static std::string GetGameID(const std::string& mods_id)
{
  return GameMods::ParseN64ModsID(mods_id).value_or(mods_id);
}

static std::string GetGameFile(const std::string& game_id)
{
  // As the AR codes: always this one, not a revision's.
  return File::GetUserPath(D_GAMESETTINGS_IDX) + game_id + ".ini";
}

std::vector<ARCode> LoadGameCodes(const std::string& mods_id, u16 revision)
{
  const std::string game_id = GetGameID(mods_id);
  if (game_id.empty())
    return {};
  std::vector<ARCode> listed;
  for (GameMods::N64Code& known : GameMods::GetN64Codes(mods_id))
    listed.push_back(std::move(known.code));
  Common::IniFile local_ini;
  local_ini.Load(GetGameFile(game_id));
  return LoadCodes(SConfig::LoadDefaultGameIni(game_id, revision), local_ini, std::move(listed));
}

bool SaveGameCodes(const std::string& mods_id, std::span<const ARCode> codes)
{
  const std::string game_id = GetGameID(mods_id);
  if (game_id.empty())
    return false;
  Common::IniFile local_ini;
  local_ini.Load(GetGameFile(game_id));
  // Not ActionReplay's, whose codes these are.
  GameShark::SaveCodes(&local_ini, codes);
  return local_ini.Save(GetGameFile(game_id));
}
}  // namespace GameShark
