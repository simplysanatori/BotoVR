/* Copyright 2026 Boto VR
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * mupen64plus' table of games (save type, rumble, timing) inside the library, so that there is no data
 * file to find. */
  .section .rodata
  .globl boto_n64_games
  .hidden boto_n64_games
boto_n64_games:
  .incbin "mupen64plus.ini"
  .globl boto_n64_games_end
  .hidden boto_n64_games_end
boto_n64_games_end:
  .byte 0
  .section .note.GNU-stack,"",%progbits
