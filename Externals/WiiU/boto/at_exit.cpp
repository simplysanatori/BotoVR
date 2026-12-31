// Copyright 2026 Boto VR
// SPDX-License-Identifier: GPL-2.0-or-later

// The library stays until the program ends, and some of Cemu's threads run until then: destroying its
// statics as the program exits would end it with an abort. All that matters is done in boto_wiiu_close.
#ifdef _WIN32
#include <windows.h>

extern "C" BOOL WINAPI _DllMainCRTStartup(HINSTANCE module, DWORD reason, LPVOID reserved);

// Where Windows enters the library (CMakeLists.txt), in place of the C runtime's.
extern "C" BOOL WINAPI BotoWiiUEntry(HINSTANCE module, DWORD reason, LPVOID reserved)
{
  if (reason == DLL_PROCESS_DETACH && reserved)
    return TRUE;  // The program is ending.
  return _DllMainCRTStartup(module, reason, reserved);
}
#else
// Only this library's own calls come here (exports.map).
extern "C" int __cxa_atexit(void (*)(void*), void*, void*)
{
  return 0;
}
#endif
