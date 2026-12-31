// Copyright 2026 Boto VR contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/GameMods/N64Codes.h"

#include <algorithm>
#include <iterator>
#include <span>
#include <utility>

#include <fmt/format.h>
#include <fmt/ranges.h>

#include "Common/Contains.h"
#include "Common/FileUtil.h"
#include "Common/StringUtil.h"

#include "Core/GameMods/GameModsInternal.h"
#include "Core/N64/GameShark.h"

namespace GameMods
{
std::string GetN64ModsID(std::string_view game_id, u32 crc1, u32 crc2)
{
  return fmt::format("{}-{:08X}{:08X}", game_id, crc1, crc2);
}

std::optional<std::string> ParseN64ModsID(std::string_view id)
{
  constexpr size_t CHECKSUMS = 16;
  if (id.size() < CHECKSUMS + 2 || id[id.size() - CHECKSUMS - 1] != '-' ||
      !std::ranges::all_of(id.substr(id.size() - CHECKSUMS), Common::IsXDigit))
  {
    return std::nullopt;
  }
  return std::string(id.substr(0, id.size() - CHECKSUMS - 1));
}

float GetN64CodeAspect(std::string_view name)
{
  std::string lower(name);
  Common::ToLower(&lower);
  if (lower.find("widescreen") == std::string::npos)
    return 0.0f;
  return lower.find("21:9") == std::string::npos ? 16.0f / 9.0f : 21.0f / 9.0f;
}

namespace Internal
{
namespace
{
// Calls function(line) for each line, without the spaces around it, until it returns false.
template <typename F>
void ForEachLine(std::string_view text, F function)
{
  while (!text.empty())
  {
    const size_t end = text.find('\n');
    if (!function(StripWhitespace(text.substr(0, end))))
      return;
    text.remove_prefix(end == text.npos ? text.size() : end + 1);
  }
}

// "[Player 1]\Infinite\Health" is "Player 1: Infinite: Health", in the group "Player 1".
void SetName(N64Code* code, std::string_view text)
{
  std::vector<std::string> parts;
  while (true)
  {
    const size_t end = text.find('\\');
    std::string_view part = StripWhitespace(text.substr(0, end));
    if (part.size() > 2 && part.front() == '[' && part.find(']') == part.size() - 1)
      part = StripWhitespace(part.substr(1, part.size() - 2));
    if (!part.empty())
      parts.emplace_back(part);
    if (end == text.npos)
      break;
    text.remove_prefix(end + 1);
  }
  if (parts.size() > 1)
    code->group = parts[0];
  code->code.name = fmt::format("{}", fmt::join(parts, ": "));
}

// One that does nothing by itself, or needs the GameShark's button, is not taken.
bool SetLines(N64Code* code, std::span<const std::string> lines)
{
  if (GameShark::ParseLines(lines, &code->code) || code->code.ops.empty())
    return false;
  const u32 last = code->code.ops.back().cmd_addr >> 28;
  return last != 0xD;
}

void Add(std::vector<N64Code>* codes, N64Code code, std::span<const std::string> lines)
{
  if (!code.code.name.empty() && SetLines(&code, lines))
    codes->push_back(std::move(code));
}
}  // namespace

// crc 635A2BFF-8B022326-C:45
// gn SUPER MARIO 64
//  cn Have\Level Select
//   cd What it does
//   A032D58C 0001
std::vector<N64Code> ParseMupen64PlusCheats(std::string_view text, std::string_view mods_id)
{
  std::vector<N64Code> codes;
  const std::optional<std::string> game_id = ParseN64ModsID(mods_id);
  if (!game_id || game_id->size() != 4)
    return codes;
  const std::string_view crcs = mods_id.substr(5);
  const std::string header = fmt::format("\ncrc {}-{}-C:{:02X}", crcs.substr(0, 8), crcs.substr(8),
                                         static_cast<u8>((*game_id)[3]));
  const size_t start = text.find(header);
  if (start == text.npos)
    return codes;
  text.remove_prefix(start + header.size());

  N64Code code;
  std::vector<std::string> lines;
  const auto finish = [&] {
    Add(&codes, std::exchange(code, {}), lines);
    lines.clear();
  };
  ForEachLine(text, [&](std::string_view line) {
    if (line.starts_with("crc "))
      return false;
    if (line.starts_with("cn "))
    {
      finish();
      SetName(&code, line.substr(3));
    }
    else if (line.starts_with("cd "))
      code.notes = StripWhitespace(line.substr(3));
    else if (!line.empty() && !line.starts_with("gn ") && !line.starts_with("//"))
      lines.emplace_back(line);
    return true;
  });
  finish();
  return codes;
}

// $Have\Level Select
// Note=What it does
// PluginList=The video plugins it is for
// 8001A0E7 00??
// 00 One
// 01 Another
std::vector<N64Code> ParseProject64Codes(std::string_view text)
{
  std::vector<N64Code> codes;
  N64Code code;
  bool other_plugin = false;
  std::string pattern;  // "00??" of all lines whose value is picked
  bool one_pattern = true;
  std::vector<std::string> lines;
  std::string choices;

  const auto finish = [&] {
    // As GameShark.h has it: the list is on the first of these lines.
    if (!pattern.empty())
    {
      const auto first =
          std::ranges::find_if(lines, [](const std::string& line) { return line.ends_with('?'); });
      if (first != lines.end())
        *first += ' ' + choices;
    }
    if (!other_plugin && one_pattern)
      Add(&codes, std::move(code), lines);
    code = {};
    other_plugin = false;
    one_pattern = true;
    pattern.clear();
    lines.clear();
    choices.clear();
  };
  ForEachLine(text, [&](std::string_view line) {
    const auto is_value = [](std::string_view digits) {
      return std::ranges::all_of(digits, [](char c) { return Common::IsXDigit(c) || c == '?'; });
    };
    if (line.starts_with('$'))
    {
      finish();
      SetName(&code, line.substr(1));
    }
    else if (line.starts_with("Note="))
      code.notes = StripWhitespace(line.substr(5));
    else if (line.starts_with("PluginList="))
      other_plugin = true;
    else if (line.size() == 13 && line[8] == ' ' &&
             std::ranges::all_of(line.substr(0, 8), Common::IsXDigit) && is_value(line.substr(9)))
    {
      const std::string_view value = line.substr(9);
      if (value.find('?') == value.npos)
      {
        lines.emplace_back(line);
        return true;
      }
      one_pattern &= pattern.empty() || pattern == value;
      pattern = value;
      lines.push_back(fmt::format("{} ????", line.substr(0, 8)));
    }
    else if (const size_t space = line.find(' '); !pattern.empty() && space != line.npos)
    {
      // The digits for the question marks.
      const size_t at = pattern.find('?');
      std::string value = pattern;
      if (static_cast<size_t>(std::ranges::count(pattern, '?')) != space ||
          pattern.find_last_of('?') != at + space - 1)
      {
        one_pattern = false;
        return true;
      }
      value.replace(at, space, line.substr(0, space));
      std::string name(StripWhitespace(line.substr(space)));
      std::ranges::replace(name, '"', '\'');
      choices += fmt::format("{}{}:\"{}\"", choices.empty() ? "" : ",", value, name);
    }
    return true;
  });
  finish();
  return codes;
}

// cheat0_desc = "Infinite Lives"
// cheat0_code = "8033B21D 0064+8033B21E 0008"
std::vector<N64Code> ParseLibretroCheats(std::string_view text)
{
  std::vector<N64Code> codes;
  N64Code code;
  ForEachLine(text, [&](std::string_view line) {
    const size_t equals = line.find(" = \"");
    if (!line.starts_with("cheat") || equals == line.npos || !line.ends_with('"') ||
        line.size() < equals + 5)
    {
      return true;
    }
    const std::string_view key = line.substr(0, equals);
    std::string value(line.substr(equals + 4, line.size() - equals - 5));
    if (key.ends_with("_desc"))
    {
      // Some are from web pages.
      for (size_t open; (open = value.find('<')) != value.npos;)
      {
        const size_t close = value.find('>', open);
        value.erase(open, close == value.npos ? value.npos : close - open + 1);
      }
      code = {};
      SetName(&code, value);
    }
    else if (key.ends_with("_code"))
    {
      std::ranges::replace(value, '+', ' ');
      std::vector<std::string> words = SplitString(value, ' ');
      std::erase(words, "");
      std::vector<std::string> lines;
      for (size_t i = 0; i < words.size(); i += 2)
        lines.push_back(words[i] + ' ' + (i + 1 < words.size() ? words[i + 1] : ""));
      Add(&codes, std::exchange(code, {}), lines);
    }
    return true;
  });
  return codes;
}

std::vector<N64CodeFile> ParseN64CodeFiles(std::string_view index, std::string_view mods_id)
{
  std::vector<N64CodeFile> files;
  std::vector<std::pair<std::string, std::string>> urls;
  ForEachLine(index, [&](std::string_view line) {
    if (!line.starts_with('!') && !line.starts_with(mods_id))
      return true;
    const std::vector<std::string> row = SplitString(std::string(line), '\t');
    if (row.size() == 3 && row[0] == "!")
      urls.emplace_back(row[1], row[2]);
    if (row.size() != 6 || row[0] != mods_id || row[3].size() != 64)
      return true;
    const auto url = std::ranges::find(urls, row[1], &std::pair<std::string, std::string>::first);
    if (url == urls.end())
      return true;
    N64CodeFile& file = files.emplace_back();
    file.source = row[1] == "project64" ? "Project64" : row[1];
    file.cheats = row[2] == "cht";
    file.sha256 = row[3];
    file.url = url->second + row[4];
    file.about = row[5];
    // A newer one has another name, so it is a download again.
    file.path = fmt::format("{}N64Codes/{}/{}-{}.{}", File::GetUserPath(D_LOAD_IDX), mods_id,
                            row[1], row[3].substr(0, 8), row[2]);
    return true;
  });
  return files;
}

static std::vector<N64CodeFile> GetFiles(const std::string& mods_id)
{
  std::string index;
  File::ReadFileToString(File::GetSysDirectory() + "GameMods/n64-code-files.tsv", index);
  return ParseN64CodeFiles(index, mods_id);
}

std::vector<N64CodeFile> GetMissingN64CodeFiles(const std::string& mods_id)
{
  std::vector<N64CodeFile> files = GetFiles(mods_id);
  std::erase_if(files, [](const N64CodeFile& file) { return File::Exists(file.path); });
  return files;
}
}  // namespace Internal

std::vector<N64Code> GetN64Codes(const std::string& mods_id)
{
  using namespace Internal;
  std::vector<N64Code> codes;
  if (!ParseN64ModsID(mods_id))
    return codes;

  const auto add = [&codes](std::vector<N64Code> more) {
    const size_t before = codes.size();
    for (N64Code& code : more)
    {
      const auto had = std::span(codes).first(before);
      if (std::ranges::any_of(had, [&](const N64Code& other) {
            return other.code.ops == code.code.ops && other.code.choices == code.code.choices;
          }))
      {
        continue;
      }
      // What is on is saved by its name.
      const std::string name = code.code.name;
      for (int number = 2; std::ranges::any_of(
               codes, [&](const N64Code& other) { return other.code.name == code.code.name; });
           ++number)
      {
        code.code.name = fmt::format("{} ({})", name, number);
      }
      codes.push_back(std::move(code));
    }
  };

  std::vector<N64Code> listed;
  for (const Entry& entry : LoadEntries(List::Mods))
  {
    if (entry.kind != "gameshark" || !Common::Contains(entry.rom_ids, mods_id))
      continue;
    N64Code code{.author = entry.author, .notes = entry.notes, .cheat = entry.category == "cheat"};
    code.code.name = entry.name;
    Add(&listed, std::move(code), entry.lines);
  }
  add(std::move(listed));

  std::string text;
  if (File::ReadFileToString(File::GetSysDirectory() + "GameMods/n64-cheats.txt", text))
    add(ParseMupen64PlusCheats(text, mods_id));
  for (const N64CodeFile& file : GetFiles(mods_id))
  {
    if (!File::ReadFileToString(file.path, text))
      continue;
    std::vector<N64Code> more =
        file.source == "libretro" ? ParseLibretroCheats(text) : ParseProject64Codes(text);
    for (N64Code& code : more)
    {
      code.author = file.source;
      code.cheat = file.cheats;
    }
    add(std::move(more));
  }
  return codes;
}
}  // namespace GameMods
