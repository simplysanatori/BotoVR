// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "VideoCommon/VR/FrameUI/GamesHost.h"

#include <atomic>
#include <mutex>
#include <utility>

namespace VR::UI
{
namespace
{
GamesHost s_host;
std::function<std::string()> s_save_report;
std::function<std::string()> s_save_crash_report;
std::mutex s_crash_mutex;
std::optional<CrashQuestion> s_crash_question;
std::mutex s_version_mutex;
std::pair<std::string, std::string> s_version;

std::mutex s_thumbnails_mutex;
ThumbnailsDownload s_thumbnails;

std::mutex s_mutex;
PublishedGames s_published;
std::atomic<u32> s_serial{0};
}  // namespace

void SetGamesHost(GamesHost host)
{
  s_host = std::move(host);
}

const GamesHost* GetGamesHost()
{
  return s_host.play ? &s_host : nullptr;
}

void SetThumbnailsDownload(ThumbnailsDownload download)
{
  std::lock_guard lock(s_thumbnails_mutex);
  s_thumbnails = std::move(download);
}

ThumbnailsDownload GetThumbnailsDownload()
{
  std::lock_guard lock(s_thumbnails_mutex);
  return s_thumbnails;
}

void SetReportSaver(std::function<std::string()> save)
{
  s_save_report = std::move(save);
}

std::string SaveReport()
{
  return s_save_report ? s_save_report() : std::string();
}

void SetCrashQuestion(CrashQuestion question, std::function<std::string()> save)
{
  s_save_crash_report = std::move(save);
  std::lock_guard lock(s_crash_mutex);
  s_crash_question = std::move(question);
}

std::optional<CrashQuestion> TakeCrashQuestion()
{
  std::lock_guard lock(s_crash_mutex);
  return std::exchange(s_crash_question, std::nullopt);
}

std::string SaveCrashReport()
{
  return s_save_crash_report ? s_save_crash_report() : std::string();
}

void SetAppVersion(std::string version, std::string full)
{
  std::lock_guard lock(s_version_mutex);
  s_version = {std::move(version), std::move(full)};
}

std::pair<std::string, std::string> GetAppVersion()
{
  std::lock_guard lock(s_version_mutex);
  return s_version;
}

void PublishGames(FrameXr::Menu::GamesList list, std::string running)
{
  std::lock_guard lock(s_mutex);
  // The same list again stays the one that was drawn.
  if (!s_published.list || !list || *s_published.list != *list)
    s_published.list = std::move(list);
  s_published.running = std::move(running);
  s_published.serial = ++s_serial;
}

PublishedGames GetPublishedGames()
{
  std::lock_guard lock(s_mutex);
  return s_published;
}

u32 GetPublishedGamesSerial()
{
  return s_serial;
}
}  // namespace VR::UI
