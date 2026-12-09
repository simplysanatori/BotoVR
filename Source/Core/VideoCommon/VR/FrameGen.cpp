// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// SPDX-License-Identifier: GPL-3.0-or-later

#include "VideoCommon/VR/FrameGen.h"

#include <array>
#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <system_error>

#include <fmt/format.h>

#include "Common/CommonPaths.h"
#include "Common/FileUtil.h"
#include "Common/Logging/Log.h"
#include "VideoCommon/VR/LSFG/lsfg.h"

namespace VR::FrameGen
{
namespace
{
constexpr const char* LOSSLESS_IN_LIBRARY = "steamapps/common/Lossless Scaling/Lossless.dll";

std::atomic<int> s_state{static_cast<int>(State::Off)};

// The menu's names of the choices (MenuSettings.cpp).
constexpr std::array<const char*, MAX_MODE + 1> MODE_NAMES{"Off", "2x", "3x", "60", "90", "120"};

bool Runs(int mode, State state)
{
  return Enabled(mode) && state == State::Running;
}

std::string Join(const std::string& base, std::string_view rel)
{
  if (base.empty())
    return {};
  std::string out = base;
  if (out.back() != '/')
    out += '/';
  out += rel;
  return out;
}

// The usual Steam folders under `home`.
std::vector<std::string> SteamRoots(const std::string& home)
{
  if (home.empty())
    return {};
  return {Join(home, ".local/share/Steam"), Join(home, ".steam/steam"),
          Join(home, ".var/app/com.valvesoftware.Steam/.local/share/Steam")};
}

void AddOnce(std::vector<std::string>* out, std::string path)
{
  if (path.empty())
    return;
  for (const std::string& have : *out)
  {
    if (have == path)
      return;
  }
  out->push_back(std::move(path));
}

std::string Home()
{
  const char* home = std::getenv("HOME");
  return home ? home : "";
}

std::string UserDir()
{
  return File::GetUserPath(D_USER_IDX);
}
}  // namespace

std::vector<std::string> CandidatePaths(const std::string& user_dir, const std::string& home,
                                        const std::string& env,
                                        const std::vector<std::string>& steam_libraries)
{
  std::vector<std::string> out;
  AddOnce(&out, env);
  AddOnce(&out, ImportedPath(user_dir));
  for (const std::string& library : steam_libraries)
    AddOnce(&out, Join(library, LOSSLESS_IN_LIBRARY));
  for (const std::string& root : SteamRoots(home))
    AddOnce(&out, Join(root, LOSSLESS_IN_LIBRARY));
#ifdef _WIN32
  AddOnce(&out, "C:/Program Files (x86)/Steam/steamapps/common/Lossless Scaling/Lossless.dll");
#endif
  return out;
}

std::vector<std::string> ParseLibraryFolders(std::string_view vdf)
{
  // Lines like:   "path"		"/home/me/SteamLibrary"   (backslashes doubled on Windows).
  std::vector<std::string> out;
  std::size_t at = 0;
  while ((at = vdf.find("\"path\"", at)) != std::string_view::npos)
  {
    at += 6;
    const std::size_t open = vdf.find('"', at);
    const std::size_t line_end = vdf.find('\n', at);
    if (open == std::string_view::npos || (line_end != std::string_view::npos && open > line_end))
      continue;
    std::string value;
    std::size_t i = open + 1;
    for (; i < vdf.size() && vdf[i] != '"'; ++i)
    {
      if (vdf[i] == '\\' && i + 1 < vdf.size())
        ++i;
      value += vdf[i];
    }
    if (i >= vdf.size())
      break;
    at = i + 1;
    AddOnce(&out, std::move(value));
  }
  return out;
}

std::vector<std::string> SteamLibraries(const std::string& home)
{
  std::vector<std::string> out;
  for (const std::string& root : SteamRoots(home))
  {
    std::ifstream file(Join(root, "steamapps/libraryfolders.vdf"));
    if (!file)
      continue;
    std::stringstream text;
    text << file.rdbuf();
    for (std::string& library : ParseLibraryFolders(text.str()))
      AddOnce(&out, std::move(library));
  }
  return out;
}

std::string ImportedPath(const std::string& user_dir)
{
  return Join(user_dir, "lsfg/Lossless.dll");
}

std::string FindDll()
{
  const char* env = std::getenv("BOTOVR_LSFG_DLL");
  const std::string home = Home();
  for (const std::string& path :
       CandidatePaths(UserDir(), home, env ? env : "", SteamLibraries(home)))
  {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec))
      continue;
    if (lsfg_dll_validate(path.c_str()) == LSFG_OK)
      return path;
  }
  return {};
}

Import ImportDll(const std::string& from_)
{
  namespace fs = std::filesystem;
  const std::string user_dir = UserDir();
  const std::string to = ImportedPath(user_dir);
  std::string from = from_;
  if (from.empty())
  {
    // The Steam libraries only: the imported one is already there.
    const std::string home = Home();
    for (const std::string& path : CandidatePaths({}, home, {}, SteamLibraries(home)))
    {
      std::error_code ec;
      if (fs::is_regular_file(path, ec))
      {
        from = path;
        break;
      }
    }
    if (from.empty())
      return Import::NotFound;
  }
  const int valid = lsfg_dll_validate(from.c_str());
  if (valid == LSFG_NOT_INSTALLED || valid == LSFG_UNREADABLE)
  {
    WARN_LOG_FMT(VIDEO, "Frame Generation: import: {}", lsfg_status_name(valid));
    return Import::NotFound;
  }
  if (valid != LSFG_OK)
  {
    WARN_LOG_FMT(VIDEO, "Frame Generation: import: {}", lsfg_status_name(valid));
    return Import::NotLossless;
  }
  std::error_code ec;
  const fs::path dest(to);
  fs::create_directories(dest.parent_path(), ec);
  if (fs::exists(dest, ec) && fs::equivalent(fs::path(from), dest, ec))
    return Import::Imported;
  fs::path temp = dest;
  temp += ".part";
  fs::remove(temp, ec);
  ec.clear();
  fs::copy_file(fs::path(from), temp, fs::copy_options::overwrite_existing, ec);
  if (!ec)
    fs::rename(temp, dest, ec);
  if (ec)
  {
    std::error_code ignored;
    fs::remove(temp, ignored);
    WARN_LOG_FMT(VIDEO, "Frame Generation: import: the copy failed: {}", ec.message());
    return Import::NotCopied;
  }
  INFO_LOG_FMT(VIDEO, "Frame Generation: Lossless.dll imported into the user folder");
  return Import::Imported;
}

void SetState(State state)
{
  s_state.store(static_cast<int>(state), std::memory_order_relaxed);
}

State GetState()
{
  return static_cast<State>(s_state.load(std::memory_order_relaxed));
}

std::string StateText(int mode, State state)
{
  if (!Enabled(mode))
    return MODE_NAMES[0];
  switch (state)
  {
  case State::NextGame:
    return "Next Game";
  case State::NoDll:
    return "No Lossless.dll";
  case State::Unsupported:
    return "Unsupported";
  case State::Error:
    return "Error";
  case State::Off:
  case State::Running:
    break;
  }
  return MODE_NAMES[static_cast<std::size_t>(mode)];
}

std::string FpsText(int mode, State state, int total_fps, int generated_fps)
{
  if (!Runs(mode, state) || total_fps <= 0)
    return "-";
  return generated_fps > 0 ? fmt::format("{} (+{})", total_fps, generated_fps) :
                             fmt::format("{} (bypass)", total_fps);
}

const char* ImportMessage(Import result)
{
  switch (result)
  {
  case Import::Imported:
    return "Lossless.dll Imported";
  case Import::NotFound:
    return "No Lossless.dll Found";
  case Import::NotLossless:
    return "Not Lossless Scaling's Lossless.dll";
  case Import::NotCopied:
    return "Lossless.dll Not Copied";
  }
  return "";
}
}  // namespace VR::FrameGen
