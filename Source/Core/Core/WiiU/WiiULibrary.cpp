// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/WiiU/WiiULibrary.h"

#include <array>
#include <cstring>
#include <memory>
#include <mutex>

#ifndef _WIN32
#include <dlfcn.h>
#endif

#include "Common/CommonPaths.h"
#include "Common/DynamicLibrary.h"
#include "Common/FileUtil.h"
#include "Common/Logging/Log.h"
#include "Common/MsgHandler.h"

#include "Core/Config/MainSettings.h"
#include "Core/WiiU/WiiUGameInfo.h"

#include "DiscIO/Enums.h"

#include "VideoCommon/VideoBackendBase.h"

namespace WiiU
{
namespace
{
bool Load(Common::DynamicLibrary* handle, Library* library, std::string* error)
{
  const std::string name = Common::DynamicLibrary::GetVersionedFilename("boto-wiiu");
#ifdef ANDROID
  // One of the app's own libraries, extracted or still in the APK: Android finds it by its name.
  const std::string path = name;
#else
  const std::string program = File::GetExeDirectory();
  std::string path;
  // Beside the program, or where an installed Boto and an AppImage have their libraries.
  for (const std::string& folder :
       {program, program + "/../lib/botovr", program + "/../lib"})
  {
    if (path.empty() && File::Exists(folder + DIR_SEP + name))
      path = folder + DIR_SEP + name;
  }
  if (path.empty())
  {
    *error =
        Common::FmtFormatT("Wii U games need {0}, and this copy of Boto VR does not have it.", name);
    return false;
  }
#endif

  if (!handle->Open(path.c_str()))
  {
#ifndef _WIN32
    const char* const reason = dlerror();
    ERROR_LOG_FMT(BOOT, "Wii U: {}: {}", path, reason ? reason : "?");
#endif
    *error = Common::FmtFormatT("Wii U games cannot start: {0} could not be loaded.", name);
    return false;
  }

  decltype(&boto_wiiu_api) api = nullptr;
  if (!handle->GetSymbol("boto_wiiu_api", &api) || api() != BOTO_WIIU_API ||
      !handle->GetSymbol("boto_wiiu_info", &library->info) ||
      !handle->GetSymbol("boto_wiiu_packs", &library->packs) ||
      !handle->GetSymbol("boto_wiiu_set_pack", &library->set_pack) ||
      !handle->GetSymbol("boto_wiiu_open", &library->open) ||
      !handle->GetSymbol("boto_wiiu_pause", &library->pause) ||
      !handle->GetSymbol("boto_wiiu_speed", &library->speed) ||
      !handle->GetSymbol("boto_wiiu_set_3d", &library->set_3d) ||
      !handle->GetSymbol("boto_wiiu_set_foveation", &library->set_foveation) ||
      !handle->GetSymbol("boto_wiiu_running", &library->running) ||
      !handle->GetSymbol("boto_wiiu_error", &library->error) ||
      !handle->GetSymbol("boto_wiiu_close", &library->close))
  {
    // It stays in memory: it has threads of its own from its start on.
    ERROR_LOG_FMT(BOOT, "Wii U: {} has interface {}, not {}", path, api ? api() : 0,
                  BOTO_WIIU_API);
    *library = {};
    *error = Common::FmtFormatT("Wii U games cannot start: {0} is from another version of Boto VR.",
                                name);
    return false;
  }

  INFO_LOG_FMT(BOOT, "Wii U: loaded {}", path);
  return true;
}

DiscIO::Region ConvertRegion(u32 region)
{
  if (region & 2)
    return DiscIO::Region::NTSC_U;
  if (region & 4)
    return DiscIO::Region::PAL;
  if (region & 1)
    return DiscIO::Region::NTSC_J;
  if (region & 0x20)
    return DiscIO::Region::NTSC_K;
  return DiscIO::Region::Unknown;
}

// "ARDE" of WUP-P-ARDE, "01" of 0001.
std::string LastCharacters(std::string_view text, size_t count)
{
  return std::string(text.size() > count ? text.substr(text.size() - count) : text);
}
}  // namespace

const Library* GetLibrary(std::string* error)
{
  static std::mutex s_mutex;
  // Never closed, also not as the program ends: its threads are still there.
  static auto* const s_handle = new Common::DynamicLibrary;
  static Library s_library;
  static std::string s_error;

  std::lock_guard lock(s_mutex);
  if (!s_library.open && s_error.empty())
    Load(s_handle, &s_library, &s_error);
  if (!s_library.open)
  {
    *error = s_error;
    return nullptr;
  }
  return &s_library;
}

std::string GetBootError()
{
  std::string error;
  if (!GetLibrary(&error))
    return error;

  std::string backend = Config::Get(Config::MAIN_GFX_BACKEND);
  if (backend.empty())
    backend = VideoBackendBase::GetDefaultBackendConfigName();
  if (backend != "Vulkan")
  {
    return Common::GetStringT("Wii U games need the Vulkan backend. Choose Vulkan as the backend "
                              "in the graphics settings.");
  }
  return {};
}

std::string GetLibraryError()
{
  std::string error;
  GetLibrary(&error);
  return error;
}

bool IsWiiUExtension(std::string_view extension)
{
  return extension == ".wua";
}

std::optional<GameInfo> ReadGameInfo(const std::string& path)
{
  std::string error;
  const Library* const library = GetLibrary(&error);
  if (!library)
    return std::nullopt;
  const auto read = std::make_unique<BotoWiiUInfo>();
  if (!library->info(path.c_str(), read.get()))
    return std::nullopt;

  GameInfo info;
  info.title_id = read->title_id;
  info.version = read->version;
  info.region = ConvertRegion(read->region);
  info.product_code = LastCharacters(read->product_code, 4);
  info.maker_id = LastCharacters(read->company_code, 2);
  info.name = read->name;
  info.publisher = read->publisher;
  if (read->has_icon)
  {
    info.icon.resize(ICON_SIZE * ICON_SIZE);
    static_assert(sizeof(read->icon) == ICON_SIZE * ICON_SIZE * sizeof(u32));
    std::memcpy(info.icon.data(), read->icon, sizeof(read->icon));
  }
  return info;
}
}  // namespace WiiU
