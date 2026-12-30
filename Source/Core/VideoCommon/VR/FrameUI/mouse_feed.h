// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.

#pragma once

#include "VideoCommon/VR/FrameUI/mouse.h"

// Reads the mouse for the headset, where a window's pointer is of no use: its counts and its buttons,
// from Linux's event nodes. From Azahar VR (devices.cpp's MouseReader), here on a thread of its own.
// Elsewhere, and where the nodes may not be read, there is none: the window's mouse stays in use.
namespace FrameXr::Input::MouseFeed {

void Start();
void Stop();

/// The running totals. Not present where there is no mouse, or none that may be read.
MouseRaw Read();

} // namespace FrameXr::Input::MouseFeed
