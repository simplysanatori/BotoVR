/* Copyright 2026 Boto VR
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Dear ImGui on a window of Windows', in the names RT64's developer inspector uses: rt64_none.cpp. */

#pragma once

#include "imgui.h"

IMGUI_IMPL_API bool ImGui_ImplWin32_Init(void* window);
IMGUI_IMPL_API void ImGui_ImplWin32_Shutdown();
IMGUI_IMPL_API void ImGui_ImplWin32_NewFrame();
