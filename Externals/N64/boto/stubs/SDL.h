/* Copyright 2026 Boto VR
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Stands in for SDL2 in libboto-n64. Boto VR has the window, the pads, the sound and its own SDL3, so
 * nothing here opens or starts anything, and no SDL library is linked. mupen64plus-core gets real
 * locks, threads and clocks; RT64 gets the types its window code names, and is told there is no
 * window. */

#ifndef BOTO_N64_SDL_H
#define BOTO_N64_SDL_H

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include <stdint.h>
#include <stdlib.h>

/* For the core: locks, threads, time. */

typedef int (*SDL_ThreadFunction)(void*);

#ifdef _WIN32

typedef struct SDL_mutex { CRITICAL_SECTION section; } SDL_mutex; /* recursive, as SDL's are */
typedef CONDITION_VARIABLE SDL_cond;
typedef struct SDL_Thread
{
  HANDLE handle;
  SDL_ThreadFunction run;
  void* data;
  int result;
} SDL_Thread;

static inline SDL_mutex* SDL_CreateMutex(void)
{
  SDL_mutex* m = (SDL_mutex*)malloc(sizeof(*m));
  if (m != NULL)
    InitializeCriticalSection(&m->section);
  return m;
}
static inline void SDL_DestroyMutex(SDL_mutex* m)
{
  if (m != NULL)
    DeleteCriticalSection(&m->section);
  free(m);
}
static inline int SDL_LockMutex(SDL_mutex* m)
{
  if (m != NULL)
    EnterCriticalSection(&m->section);
  return 0;
}
static inline int SDL_UnlockMutex(SDL_mutex* m)
{
  if (m != NULL)
    LeaveCriticalSection(&m->section);
  return 0;
}

static inline SDL_cond* SDL_CreateCond(void)
{
  SDL_cond* c = (SDL_cond*)malloc(sizeof(*c));
  if (c != NULL)
    InitializeConditionVariable(c);
  return c;
}
static inline void SDL_DestroyCond(SDL_cond* c) { free(c); }
static inline int SDL_CondSignal(SDL_cond* c)
{
  WakeConditionVariable(c);
  return 0;
}
static inline int SDL_CondWait(SDL_cond* c, SDL_mutex* m)
{
  return SleepConditionVariableCS(c, &m->section, INFINITE) ? 0 : -1;
}

static inline DWORD WINAPI boto_n64_thread_main(LPVOID p)
{
  SDL_Thread* t = (SDL_Thread*)p;
  t->result = t->run(t->data);
  return 0;
}
static inline SDL_Thread* SDL_CreateThread(SDL_ThreadFunction run, const char* name, void* data)
{
  SDL_Thread* t = (SDL_Thread*)calloc(1, sizeof(*t));
  (void)name;
  if (t == NULL)
    return NULL;
  t->run = run;
  t->data = data;
  t->handle = CreateThread(NULL, 0, boto_n64_thread_main, t, 0, NULL);
  if (t->handle == NULL)
  {
    free(t);
    return NULL;
  }
  return t;
}
static inline void SDL_WaitThread(SDL_Thread* t, int* status)
{
  if (t == NULL)
    return;
  WaitForSingleObject(t->handle, INFINITE);
  CloseHandle(t->handle);
  if (status != NULL)
    *status = t->result;
  free(t);
}

static inline uint32_t SDL_GetTicks(void) { return (uint32_t)GetTickCount64(); }
static inline void SDL_Delay(uint32_t ms) { Sleep(ms); }

#else

#include <pthread.h>
#include <time.h>

typedef struct SDL_mutex { pthread_mutex_t mutex; } SDL_mutex;
typedef pthread_cond_t SDL_cond;
typedef struct SDL_Thread
{
  pthread_t id;
  SDL_ThreadFunction run;
  void* data;
  int result;
} SDL_Thread;

static inline SDL_mutex* SDL_CreateMutex(void)
{
  SDL_mutex* m = (SDL_mutex*)malloc(sizeof(*m));
  pthread_mutexattr_t a;
  if (m == NULL)
    return NULL;
  pthread_mutexattr_init(&a);
  pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE); /* as SDL's are */
  pthread_mutex_init(&m->mutex, &a);
  pthread_mutexattr_destroy(&a);
  return m;
}
static inline void SDL_DestroyMutex(SDL_mutex* m)
{
  if (m != NULL)
    pthread_mutex_destroy(&m->mutex);
  free(m);
}
static inline int SDL_LockMutex(SDL_mutex* m) { return m != NULL ? pthread_mutex_lock(&m->mutex) : 0; }
static inline int SDL_UnlockMutex(SDL_mutex* m) { return m != NULL ? pthread_mutex_unlock(&m->mutex) : 0; }

static inline SDL_cond* SDL_CreateCond(void)
{
  SDL_cond* c = (SDL_cond*)malloc(sizeof(*c));
  if (c != NULL)
    pthread_cond_init(c, NULL);
  return c;
}
static inline void SDL_DestroyCond(SDL_cond* c)
{
  if (c != NULL)
    pthread_cond_destroy(c);
  free(c);
}
static inline int SDL_CondSignal(SDL_cond* c) { return pthread_cond_signal(c); }
static inline int SDL_CondWait(SDL_cond* c, SDL_mutex* m) { return pthread_cond_wait(c, &m->mutex); }

static inline void* boto_n64_thread_main(void* p)
{
  SDL_Thread* t = (SDL_Thread*)p;
  t->result = t->run(t->data);
  return NULL;
}
static inline SDL_Thread* SDL_CreateThread(SDL_ThreadFunction run, const char* name, void* data)
{
  SDL_Thread* t = (SDL_Thread*)calloc(1, sizeof(*t));
  (void)name;
  if (t == NULL)
    return NULL;
  t->run = run;
  t->data = data;
  if (pthread_create(&t->id, NULL, boto_n64_thread_main, t) != 0)
  {
    free(t);
    return NULL;
  }
  return t;
}
static inline void SDL_WaitThread(SDL_Thread* t, int* status)
{
  if (t == NULL)
    return;
  pthread_join(t->id, NULL);
  if (status != NULL)
    *status = t->result;
  free(t);
}

static inline uint32_t SDL_GetTicks(void)
{
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (uint32_t)(t.tv_sec * 1000 + t.tv_nsec / 1000000);
}
static inline void SDL_Delay(uint32_t ms)
{
  struct timespec t;
  t.tv_sec = ms / 1000;
  t.tv_nsec = (long)(ms % 1000) * 1000000;
  nanosleep(&t, NULL);
}

#endif

/* "Somebody else has SDL running": the core then never quits it. */
static inline uint32_t SDL_WasInit(uint32_t flags) { return flags != 0 ? flags : 1; }
static inline void SDL_Quit(void) {}

/* For RT64: types it names, and a window that can't be made. */

typedef uint32_t Uint32;
typedef int32_t Sint32;
typedef uint8_t Uint8;
typedef enum { SDL_FALSE = 0, SDL_TRUE = 1 } SDL_bool;
typedef struct SDL_Window SDL_Window;
typedef struct SDL_Renderer SDL_Renderer;
typedef int32_t SDL_Keycode;
typedef enum
{
  SDL_SCANCODE_UNKNOWN = 0,
  SDL_SCANCODE_F1 = 58,
  SDL_SCANCODE_F2 = 59,
  SDL_SCANCODE_F3 = 60,
  SDL_SCANCODE_F4 = 61,
  SDL_SCANCODE_F10 = 67
} SDL_Scancode;
enum { KMOD_SHIFT = 0x0003, KMOD_CTRL = 0x00c0, KMOD_ALT = 0x0300, KMOD_GUI = 0x0c00 };
enum
{
  SDL_KEYDOWN = 0x300,
  SDL_KEYUP = 0x301,
  SDL_MOUSEMOTION = 0x400,
  SDL_MOUSEBUTTONDOWN = 0x401,
  SDL_MOUSEBUTTONUP = 0x402,
  SDL_MOUSEWHEEL = 0x403
};
typedef struct
{
  SDL_Scancode scancode;
  SDL_Keycode sym;
  uint16_t mod;
} SDL_Keysym;
typedef union SDL_Event
{
  Uint32 type;
  struct
  {
    Uint32 type;
    SDL_Keysym keysym;
  } key;
} SDL_Event;
typedef int (*SDL_EventFilter)(void* userdata, SDL_Event* event);
typedef struct
{
  Uint32 format;
  int w, h, refresh_rate;
  void* driverdata;
} SDL_DisplayMode;
typedef struct { Uint8 major, minor, patch; } SDL_version;
#ifdef _WIN32
typedef struct { SDL_version version; struct { struct { struct HWND__* window; } win; } info; } SDL_SysWMinfo;
#else
typedef struct { SDL_version version; } SDL_SysWMinfo;
#endif
#define SDL_VERSION(v) ((v)->major = 2, (v)->minor = 0, (v)->patch = 0)
#define SDL_INIT_VIDEO 0x20u
#define SDL_WINDOW_VULKAN 0x10000000u
#define SDL_WINDOW_RESIZABLE 0x20u
#define SDL_WINDOW_FULLSCREEN_DESKTOP 0x1001u

static inline const char* SDL_GetError(void) { return "Boto VR has the window"; }
static inline int SDL_VideoInit(const char* driver) { (void)driver; return -1; }
static inline int SDL_GetDesktopDisplayMode(int d, SDL_DisplayMode* m) { (void)d; (void)m; return -1; }
static inline int SDL_GetCurrentDisplayMode(int d, SDL_DisplayMode* m) { (void)d; (void)m; return -1; }
static inline int SDL_GetWindowDisplayIndex(SDL_Window* w) { (void)w; return -1; }
static inline SDL_Window* SDL_GetWindowFromID(Uint32 id) { (void)id; return NULL; }
static inline SDL_Window* SDL_CreateWindow(const char* t, int x, int y, int w, int h, Uint32 f)
{
  (void)t; (void)x; (void)y; (void)w; (void)h; (void)f;
  return NULL;
}
static inline SDL_bool SDL_GetWindowWMInfo(SDL_Window* w, SDL_SysWMinfo* i) { (void)w; (void)i; return SDL_FALSE; }
static inline int SDL_SetWindowFullscreen(SDL_Window* w, Uint32 f) { (void)w; (void)f; return -1; }
static inline void SDL_GetWindowPosition(SDL_Window* w, int* x, int* y) { (void)w; *x = 0; *y = 0; }
static inline void SDL_GetWindowSizeInPixels(SDL_Window* w, int* x, int* y) { (void)w; *x = 0; *y = 0; }
static inline SDL_bool SDL_GetEventFilter(SDL_EventFilter* f, void** u) { (void)f; (void)u; return SDL_FALSE; }
static inline void SDL_SetEventFilter(SDL_EventFilter f, void* u) { (void)f; (void)u; }
static inline SDL_Keycode SDL_GetKeyFromScancode(SDL_Scancode s) { (void)s; return 0; }

#endif
