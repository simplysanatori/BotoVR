// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "VideoCommon/N64Video.h"

namespace N64Video
{
// TODO: N64 games have no picture yet: this is where Boto's Vulkan device and its frames go.
Connection Connect()
{
  return {};
}

void Disconnect()
{
}
}  // namespace N64Video
