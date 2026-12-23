// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/N64/N64Library.h"

#include <array>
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

#include "VideoCommon/VideoBackendBase.h"

namespace N64
{
bool LoadLibraryFrom(std::span<const std::string> folders, Common::DynamicLibrary* handle,
                     Library* library, std::string* error)
{
  const std::string name = Common::DynamicLibrary::GetVersionedFilename("boto-n64");
#ifdef ANDROID
  // One of the app's own libraries, extracted or still in the APK: Android finds it by its name.
  const std::string path = name;
#else
  std::string path;
  for (const std::string& folder : folders)
  {
    if (!File::Exists(folder + DIR_SEP + name))
      continue;
    path = folder + DIR_SEP + name;
    break;
  }
  if (path.empty())
  {
    *error =
        Common::FmtFormatT("N64 games need {0}, and this copy of Boto VR does not have it.", name);
    return false;
  }
#endif

  if (!handle->Open(path.c_str()))
  {
#ifndef _WIN32
    const char* const reason = dlerror();
    ERROR_LOG_FMT(BOOT, "N64: {}: {}", path, reason ? reason : "?");
#endif
    *error = Common::FmtFormatT("N64 games cannot start: {0} could not be loaded.", name);
    return false;
  }

  decltype(&boto_n64_api) api = nullptr;
  if (!handle->GetSymbol("boto_n64_api", &api) || api() != BOTO_N64_API ||
      !handle->GetSymbol("boto_n64_open", &library->open) ||
      !handle->GetSymbol("boto_n64_run_frame", &library->run_frame) ||
      !handle->GetSymbol("boto_n64_save_state", &library->save_state) ||
      !handle->GetSymbol("boto_n64_load_state", &library->load_state) ||
      !handle->GetSymbol("boto_n64_reset", &library->reset) ||
      !handle->GetSymbol("boto_n64_set_cheats", &library->set_cheats) ||
      !handle->GetSymbol("boto_n64_memory", &library->memory) ||
      !handle->GetSymbol("boto_n64_error", &library->error) ||
      !handle->GetSymbol("boto_n64_frame_rate", &library->frame_rate) ||
      !handle->GetSymbol("boto_n64_close", &library->close))
  {
    ERROR_LOG_FMT(BOOT, "N64: {} has interface {}, not {}", path, api ? api() : 0, BOTO_N64_API);
    handle->Close();
    *library = {};
    *error =
        Common::FmtFormatT("N64 games cannot start: {0} is from another version of Boto VR.", name);
    return false;
  }

  INFO_LOG_FMT(BOOT, "N64: loaded {}", path);
  return true;
}

const Library* GetLibrary(std::string* error)
{
  static std::mutex s_mutex;
  static Common::DynamicLibrary s_handle;
  static Library s_library;

  std::lock_guard lock(s_mutex);
  if (!s_handle.IsOpen())
  {
    const std::string program = File::GetExeDirectory();
    // Beside the program, or where an installed Boto and an AppImage have their libraries.
    const std::array<std::string, 3> folders{program, program + "/../lib/botovr",
                                             program + "/../lib"};
    if (!LoadLibraryFrom(folders, &s_handle, &s_library, error))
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
    return Common::GetStringT("N64 games need the Vulkan backend. Choose Vulkan as the backend in "
                              "the graphics settings.");
  }
  return {};
}
}  // namespace N64
