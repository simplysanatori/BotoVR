/* Copyright 2026 Boto VR
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * What a .wua says about its game, for the game list. Nothing of the emulator has to be started. */

#include <algorithm>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "Cafe/TitleList/TitleInfo.h"
#include "boto_wiiu.h"
#include "util/helpers/ZArchiveHelpers.h"

namespace
{
constexpr uint64 MAX_FILE = 4 * 1024 * 1024; /* the two that are read are far below it */
constexpr size_t TGA_HEADER = 18;

std::optional<std::vector<uint8>> ReadFile(ZArchiveReader& archive, const std::string& path)
{
  const ZArchiveNodeHandle node = archive.LookUp(path, true, false);
  if (node == ZARCHIVE_INVALID_NODE)
    return {};
  const uint64 size = archive.GetFileSize(node);
  if (size == 0 || size > MAX_FILE)
    return {};
  std::vector<uint8> data(size);
  if (archive.ReadFromFile(node, 0, size, data.data()) != size)
    return {};
  return data;
}

/* English, or the first language that has one. */
std::string Choose(const std::array<std::string, 12>& names)
{
  const std::string& english = names[size_t(CafeConsoleLanguage::EN)];
  if (!english.empty())
    return english;
  const auto any = std::find_if(names.begin(), names.end(), [](const auto& n) { return !n.empty(); });
  return any == names.end() ? std::string() : *any;
}

template <size_t N>
void Copy(char (&to)[N], const std::string& from)
{
  size_t size = std::min(from.size(), N - 1);
  /* Not in the middle of a character. */
  while (size < from.size() && size > 0 && (uint8(from[size]) & 0xC0) == 0x80)
    --size;
  std::memcpy(to, from.data(), size);
  to[size] = '\0';
}

/* Plain 32-bit pictures only, which is what the console takes. */
bool ReadIcon(const std::vector<uint8>& tga, uint8_t* out)
{
  constexpr size_t side = BOTO_WIIU_ICON;
  if (tga.size() < TGA_HEADER || tga[1] != 0 || tga[2] != 2 || tga[16] != 32 ||
      (tga[12] | tga[13] << 8) != side || (tga[14] | tga[15] << 8) != side ||
      tga.size() < TGA_HEADER + tga[0] + side * side * 4)
    return false;
  const uint8* const pixels = tga.data() + TGA_HEADER + tga[0];
  const bool from_top = tga[17] & 0x20;
  for (size_t y = 0; y < side; ++y)
  {
    const uint8* from = pixels + (from_top ? y : side - 1 - y) * side * 4;
    for (size_t x = 0; x < side; ++x, from += 4, out += 4)
    {
      out[0] = from[2];
      out[1] = from[1];
      out[2] = from[0];
      out[3] = from[3];
    }
  }
  return true;
}
}  // namespace

int boto_wiiu_info(const char* path, BotoWiiUInfo* info)
{
  *info = {};
  try
  {
    const std::unique_ptr<ZArchiveReader> archive{ZArchiveHelpers::OpenReader(_utf8ToPath(path))};
    if (!archive)
      return 0;
    const ZArchiveNodeHandle root = archive->LookUp("", false, true);
    std::string folder;
    for (uint32 i = 0; i < archive->GetDirEntryCount(root); ++i)
    {
      ZArchiveReader::DirEntry entry;
      TitleId id;
      uint16 version;
      if (!archive->GetDirEntry(root, i, entry) || !entry.isDirectory ||
          !TitleInfo::ParseWuaTitleFolderName(entry.name, id, version))
        continue;
      switch (TitleIdParser(id).GetType())
      {
      case TitleIdParser::TITLE_TYPE::BASE_TITLE:
      case TitleIdParser::TITLE_TYPE::BASE_TITLE_DEMO:
        if (!folder.empty() && id != info->title_id)
          return 0; /* two games in one file: which one would start? */
        info->title_id = id;
        folder = entry.name;
        break;
      case TitleIdParser::TITLE_TYPE::BASE_TITLE_UPDATE:
        break;
      case TitleIdParser::TITLE_TYPE::AOC:
        info->has_extra_content = 1;
        continue;
      default:
        continue;
      }
      info->version = std::max<uint32>(info->version, version);
    }
    if (folder.empty())
      return 0;

    std::optional<std::vector<uint8>> xml = ReadFile(*archive, folder + "/meta/meta.xml");
    if (!xml)
      return 0;
    const std::unique_ptr<ParsedMetaXml> meta{ParsedMetaXml::Parse(xml->data(), xml->size())};
    if (!meta)
      return 0;
    info->region = uint32(meta->GetRegion());
    Copy(info->product_code, meta->GetProductCode());
    Copy(info->company_code, meta->GetCompanyCode());
    Copy(info->name, Choose(meta->m_long_name));
    Copy(info->publisher, Choose(meta->m_publisher));
    if (const auto icon = ReadFile(*archive, folder + "/meta/iconTex.tga"))
      info->has_icon = ReadIcon(*icon, info->icon);
    return 1;
  }
  catch (const std::exception&)
  {
    return 0;
  }
}
