/* Copyright 2026 Boto VR
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * What RT64's developer inspector wants from SDL2 and from the desktop's file dialogs. The library has
 * neither: Boto VR has the window. */

#include "SDL.h"
#include "imgui/imgui_impl_sdl2_custom.h"
#include "nfd.h"

ImGuiKey ImGui_ImplSDL2_KeyEventToImGuiKey(SDL_Keycode, SDL_Scancode) { return ImGuiKey_None; }
bool ImGui_ImplSDL2_InitForOther(SDL_Window*) { return false; }
void ImGui_ImplSDL2_Shutdown() {}
void ImGui_ImplSDL2_NewFrame() {}
bool ImGui_ImplSDL2_ProcessEvent(const SDL_Event*) { return false; }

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
