// Copyright 2026 Boto VR
// SPDX-License-Identifier: GPL-2.0-or-later

// The library stays until the program ends, and some of Cemu's threads run until then: destroying its
// statics as the program exits would end it with an abort. All that matters is done in boto_wiiu_close.
// Only this library's own calls come here (exports.map).
extern "C" int __cxa_atexit(void (*)(void*), void*, void*)
{
  return 0;
}
