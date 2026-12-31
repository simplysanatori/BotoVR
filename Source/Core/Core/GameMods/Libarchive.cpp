// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/GameMods/Libarchive.h"

#include <algorithm>
#include <filesystem>
#include <optional>
#include <vector>

#include <archive.h>
#include <archive_entry.h>

#include "Common/FileUtil.h"
#include "Common/IOFile.h"
#include "Common/Logging/Log.h"
#include "Common/ScopeGuard.h"

#include "Core/GameMods/GameModsInternal.h"

namespace fs = std::filesystem;

namespace GameMods::Internal
{
constexpr const char* DAMAGED = "The file could not be unpacked (is it damaged?).";
constexpr u64 SPARE = 64ULL << 20;

std::string ExtractWithLibarchive(const std::string& archive_path, const std::string& dir,
                                  const std::function<bool()>& stopped,
                                  const std::function<void(u64, u64)>& progress)
{
  archive* const reader = archive_read_new();
  if (!reader)
    return DAMAGED;
  Common::ScopeGuard free_guard{[&] { archive_read_free(reader); }};
  archive_read_support_format_7zip(reader);
  archive_read_support_format_rar(reader);
  archive_read_support_format_rar5(reader);
  const auto damaged = [&] {
    const char* const why = archive_error_string(reader);
    WARN_LOG_FMT(COMMON, "GameMods: libarchive: {}", why ? why : "unknown error");
    return std::string(DAMAGED);
  };
  std::vector<u8> buffer(1 << 16);
  if (archive_read_open_filename(reader, archive_path.c_str(), buffer.size()) != ARCHIVE_OK)
    return damaged();

  const u64 total = File::GetSize(archive_path);
  u64 told = 0;
  const auto tell = [&] {
    // A 7z file's list is at its end, and is read first.
    const u64 read =
        std::min(static_cast<u64>(std::max<s64>(archive_filter_bytes(reader, -1), 0)), total);
    if (progress && read >= told + (1 << 20))
      progress(told = read, total);
  };
  if (progress)
    progress(0, total);

  const fs::path root(dir);
  std::error_code ec;
  fs::create_directories(root, ec);
  while (true)
  {
    if (stopped())
      return "Cancelled.";
    archive_entry* entry = nullptr;
    const int result = archive_read_next_header(reader, &entry);
    if (result == ARCHIVE_EOF)
      return {};
    if (result != ARCHIVE_OK && result != ARCHIVE_WARN)
      return damaged();
    const auto type = archive_entry_filetype(entry);
    if ((type != AE_IFREG && type != AE_IFDIR) || archive_entry_hardlink(entry))
      return "The archive holds links or special files, which are not allowed.";
    const char* const name = archive_entry_pathname_utf8(entry);
    if (!name)
      return damaged();
    const std::optional<std::string> safe = SafeRelativePath(name);
    if (!safe)
      return "The archive holds a file with an unsafe path, so it was not unpacked.";
    const fs::path target = root / *safe;
    if (type == AE_IFDIR)
    {
      fs::create_directories(target, ec);
      continue;
    }
    if (archive_entry_size_is_set(entry))
    {
      const u64 needed = static_cast<u64>(std::max<s64>(archive_entry_size(entry), 0)) + SPARE;
      if (const auto space = fs::space(root, ec); !ec && space.available < needed)
        return SpaceError(needed);
    }
    fs::create_directories(target.parent_path(), ec);
    File::IOFile out(target.string(), "wb");
    if (!out)
      return "A file could not be written.";
    while (true)
    {
      const la_ssize_t size = archive_read_data(reader, buffer.data(), buffer.size());
      if (size < 0)
        return damaged();
      if (size == 0)
        break;
      if (!out.WriteBytes(buffer.data(), static_cast<size_t>(size)))
        return "A file could not be written (is the disk full?).";
      tell();
      if (stopped())
        return "Cancelled.";
    }
  }
}
}  // namespace GameMods::Internal
