/* Copyright 2026 Boto VR
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * RT64 on Boto's Vulkan device, for the rest of the library. Every call comes from the thread the
 * console runs on. One game at a time. */

#ifndef BOTO_N64_VIDEO_H
#define BOTO_N64_VIDEO_H

#include "boto_n64.h"
#include "m64p_plugin.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 0: failed, `error` says why. */
int boto_video_open(const BotoN64Vulkan* vulkan, const BotoN64Video* video, GFX_INFO info,
                    void (*log)(int level, const char* text), char* error, size_t error_size);

/* The video plugin's ProcessDList, ProcessRDPList and UpdateScreen. */
void boto_video_dlist(void);
void boto_video_rdplist(void);
void boto_video_vi(void);

/* The console's memory is another one: a state was loaded. */
void boto_video_state_loaded(void);

/* Null, or why this game can't be drawn. To be asked after each call: the game stops with it. */
const char* boto_video_error(void);

/* Also after a failed open or an error. Opening again works. */
void boto_video_close(void);

#ifdef __cplusplus
}
#endif

#endif
