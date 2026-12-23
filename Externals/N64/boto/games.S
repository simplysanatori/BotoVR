/* Copyright 2026 Boto VR
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * mupen64plus' table of games (save type, rumble, timing) inside the library, so that there is no data
 * file to find. */
#ifdef _WIN32
  .section .rdata,"dr"
  .globl boto_n64_games
#else
  .section .rodata
  .globl boto_n64_games
  .hidden boto_n64_games
#endif
boto_n64_games:
  .incbin "mupen64plus.ini"
  .globl boto_n64_games_end
#ifndef _WIN32
  .hidden boto_n64_games_end
#endif
boto_n64_games_end:
  .byte 0
#ifndef _WIN32
  .section .note.GNU-stack,"",%progbits
#endif
