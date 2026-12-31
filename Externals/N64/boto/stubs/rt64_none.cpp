/* Copyright 2026 Boto VR
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * What RT64's developer inspector wants from SDL2, from a window of Windows and from the desktop's file
 * dialogs. The library has none of these: Boto VR has the window. */

#ifdef _WIN32
#include <windows.h>
#endif

#include "SDL.h"
#include "imgui/imgui_impl_sdl2_custom.h"
#include "nfd.h"
#ifdef _WIN32
#include "imgui/backends/imgui_impl_win32.h"
#endif

ImGuiKey ImGui_ImplSDL2_KeyEventToImGuiKey(SDL_Keycode, SDL_Scancode) { return ImGuiKey_None; }
bool ImGui_ImplSDL2_InitForOther(SDL_Window*) { return false; }
void ImGui_ImplSDL2_Shutdown() {}
void ImGui_ImplSDL2_NewFrame() {}
bool ImGui_ImplSDL2_ProcessEvent(const SDL_Event*) { return false; }

#ifdef _WIN32
bool ImGui_ImplWin32_Init(void*) { return false; }
void ImGui_ImplWin32_Shutdown() {}
void ImGui_ImplWin32_NewFrame() {}
LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM) { return 0; }
#endif

extern "C" {
nfdresult_t NFD_Init(void) { return NFD_ERROR; }
void NFD_Quit(void) {}
void NFD_FreePathN(nfdnchar_t*) {}
nfdresult_t NFD_OpenDialogN(nfdnchar_t**, const nfdnfilteritem_t*, nfdfiltersize_t, const nfdnchar_t*)
{
  return NFD_ERROR;
}
nfdresult_t NFD_SaveDialogN(nfdnchar_t**, const nfdnfilteritem_t*, nfdfiltersize_t, const nfdnchar_t*,
                            const nfdnchar_t*)
{
  return NFD_ERROR;
}
nfdresult_t NFD_PickFolderN(nfdnchar_t**, const nfdnchar_t*) { return NFD_ERROR; }
}
