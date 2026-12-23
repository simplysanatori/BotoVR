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

/* Every vertical interrupt, in the middle of it. */
void boto_core_vi(void);
/* At the end of every interrupt. After a vertical one it ends the frame, once the console is at a point
 * where a state can be saved or loaded (`whole`). */
void boto_core_interrupt_done(int whole);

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

/* A state in memory, in mupen64plus' own format. Only in boto_host_frame(1). */
size_t boto_core_state_size(void);
void boto_core_state_save(void* state);
/* savestates_memory_* of savestates.h. Nothing is touched yet. */
int boto_core_state_check(const void* state, size_t size);
void boto_core_state_load(void* state); /* a checked one, which may be changed */
const void* boto_core_memory(size_t* size);
/* The console's reset button. Only in boto_host_frame(1). */
void boto_core_reset(void);
/* The player's cheats, by a name that no other one has: the core has some of its own for a few games.
 * While the core stands still. What was at their addresses is put back when they go off. */
int boto_core_cheat_add(const char* name, const m64p_cheat_code* codes, int count); /* on */
void boto_core_cheat_set(const char* name, int on);

/* In boto_n64.cpp. */
void boto_host_log(int level, const char* text);
int boto_host_video_open(GFX_INFO info); /* 0: failed, and boto_core_stop() knows why */
void boto_host_video_close(void);
void boto_host_dlist(void);
void boto_host_rdplist(void);
void boto_host_vi(void); /* the picture */
void boto_host_frame(int whole); /* the end of a frame: returns when the next one is wanted */
void boto_host_audio(const uint32_t* words, size_t frames, uint32_t rate); /* left in the high half */
int boto_host_pad(int port, uint32_t* keys); /* 0: nothing plugged in */
void boto_host_rumble(int port, int on);
void boto_host_started(int frames_per_second); /* before the first instruction */

#ifdef __cplusplus
}
#endif

#endif
