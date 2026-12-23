/* Copyright 2026 Boto VR
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef BOTO_N64_SDL_VULKAN_H
#define BOTO_N64_SDL_VULKAN_H

#include "SDL.h"

/* Templates, so that this needs no Vulkan header before RT64 brings its own. */
template <typename Instance, typename Surface>
static inline SDL_bool SDL_Vulkan_CreateSurface(SDL_Window*, Instance, Surface*)
{
  return SDL_FALSE;
}
static inline SDL_bool SDL_Vulkan_GetInstanceExtensions(SDL_Window*, uint32_t*, const char**)
{
  return SDL_FALSE;
}

#endif
