/* Copyright 2026 Boto VR
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * mupen64plus-core and rsp-hle as one game that runs from start to end: the C side of boto_n64.cpp,
 * and what my changes inside the core call. All on the core's own thread. */

#ifndef BOTO_CORE_H
#define BOTO_CORE_H

#include <setjmp.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "api/m64p_types.h"
#include "api/m64p_plugin.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Every vertical interrupt: returns when the next frame is wanted. */
void boto_core_vi(void);

/* mupen64plus.ini, which is inside the library. */
FILE* boto_core_games(void);

/* Where upstream calls exit() or runs in circles: back to run_r4300(), which then ends as usual. */
extern jmp_buf boto_core_escape;
void boto_core_crashed(const char* why) __attribute__((noreturn));

/* Runs a game until boto_core_stop() or its own end. Null when it ended as asked, else why not. */
const char* boto_core_run(const void* rom, size_t rom_size, const char* save_dir);
/* The game ends at the next interrupt. `why` is a text that stays, or null. The first one counts. */
void boto_core_stop(const char* why);
/* From another thread, for a game that doesn't come to an interrupt any more. */
void boto_core_interrupt(void);

/* In boto_n64.cpp. */
void boto_host_log(int level, const char* text);
int boto_host_video_open(GFX_INFO info); /* 0: failed, and boto_core_stop() knows why */
void boto_host_video_close(void);
void boto_host_dlist(void);
void boto_host_rdplist(void);
void boto_host_vi(void); /* the picture; the wait for the next frame is boto_core_vi() */
void boto_host_audio(const uint32_t* words, size_t frames, uint32_t rate); /* left in the high half */
int boto_host_pad(int port, uint32_t* keys); /* 0: nothing plugged in */
void boto_host_rumble(int port, int on);
void boto_host_started(int frames_per_second); /* before the first instruction */

#ifdef __cplusplus
}
#endif

#endif
