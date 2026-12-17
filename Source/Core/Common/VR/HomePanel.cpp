// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Common/VR/HomePanel.h"

#include <atomic>
#include <mutex>
#include <utility>

namespace Common::VR::HomePanel
{
namespace
{
std::mutex s_mutex;
std::function<void(const HomePanelEvent&)> s_handler;
std::shared_ptr<const HomePanelImage> s_image;
std::atomic<bool> s_shown{false};
}  // namespace

void SetHandler(std::function<void(const HomePanelEvent&)> handler)
{
  std::lock_guard lock(s_mutex);
  s_handler = std::move(handler);
  if (!s_handler)
    s_image.reset();
}

bool HasHandler()
{
  std::lock_guard lock(s_mutex);
  return static_cast<bool>(s_handler);
}

void Send(const HomePanelEvent& event)
{
  std::function<void(const HomePanelEvent&)> handler;
  {
    std::lock_guard lock(s_mutex);
    handler = s_handler;
  }
  if (handler)
    handler(event);
}

void SetImage(std::shared_ptr<const HomePanelImage> image)
{
  std::lock_guard lock(s_mutex);
  s_image = std::move(image);
}

std::shared_ptr<const HomePanelImage> GetImage()
{
  std::lock_guard lock(s_mutex);
  return s_image;
}

void SetShown(bool shown)
{
  s_shown.store(shown, std::memory_order_release);
}

bool IsShown()
{
  return s_shown.load(std::memory_order_acquire);
}
}  // namespace Common::VR::HomePanel
