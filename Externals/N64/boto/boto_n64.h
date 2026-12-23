/* Copyright 2026 Boto VR
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The one interface between Boto VR and its N64 part (libboto-n64: mupen64plus-core, rsp-hle and
 * RT64). It is a library of its own with only these names visible, because RT64 carries its own
 * copies of libraries Boto has too. Plain C, no types of either side. */

#ifndef BOTO_N64_H
#define BOTO_N64_H

#include <stddef.h>
#include <stdint.h>
#include <vulkan/vulkan_core.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BOTO_N64_API 5

/* The N64 pad's own bits, as mupen64plus' BUTTONS has them. */
enum
{
  BOTO_N64_DPAD_R = 1 << 0, BOTO_N64_DPAD_L = 1 << 1, BOTO_N64_DPAD_D = 1 << 2, BOTO_N64_DPAD_U = 1 << 3,
  BOTO_N64_START = 1 << 4, BOTO_N64_Z = 1 << 5, BOTO_N64_B = 1 << 6, BOTO_N64_A = 1 << 7,
  BOTO_N64_C_R = 1 << 8, BOTO_N64_C_L = 1 << 9, BOTO_N64_C_D = 1 << 10, BOTO_N64_C_U = 1 << 11,
  BOTO_N64_R = 1 << 12, BOTO_N64_L = 1 << 13
};

typedef struct
{
  uint16_t buttons;
  int8_t stick_x, stick_y; /* -80 to 80, right and up positive */
} BotoN64Pad;

/* The library calls audio, read_pad and rumble inside boto_n64_open and boto_n64_run_frame, on their
 * thread. log comes from any thread. */
typedef struct
{
  void* user;
  void (*log)(void* user, int level, const char* text); /* 1 error, 2 warning, 3 info */
  void (*audio)(void* user, const int16_t* stereo, size_t frames, uint32_t rate);
  int (*read_pad)(void* user, int port, BotoN64Pad* pad); /* 0: nothing plugged in */
  void (*rumble)(void* user, int port, int on);
} BotoN64Host;

/* Boto's own device. The library never makes, or destroys, an instance or device. */
typedef struct
{
  PFN_vkGetInstanceProcAddr get_instance_proc_addr;
  VkInstance instance;
  VkPhysicalDevice physical_device;
  VkDevice device;
  uint32_t queue_family;
  VkQueue queue;
  /* Held around every use of the queue: Boto and the headset's runtime use it too. */
  void* user;
  void (*lock_queue)(void* user);
  void (*unlock_queue)(void* user);
  const char* const* device_extensions; /* those that are on */
  uint32_t device_extension_count;
  const VkPhysicalDeviceFeatures2* features; /* those that are on */
} BotoN64Vulkan;

typedef struct
{
  float offset[3];   /* the eye from the game's camera, in metres, right, up and back positive */
  float rotation[4]; /* the head's, x y z w */
  float left, right, up, down; /* tangents, left and down negative */
} BotoN64Eye;

enum
{
  BOTO_N64_FLAT = 0,   /* one flat picture */
  BOTO_N64_EYES = 1,   /* the world as eyes[] see it, the HUD apart */
  BOTO_N64_SCREEN = 2, /* the flat picture for each eye, its 3D moved across by its depth */
};

typedef struct
{
  int stereo; /* one of the above */
  uint32_t width, height;
  float units_per_metre;
  BotoN64Eye eyes[2];
  /* BOTO_N64_SCREEN: how far each eye's picture moves at infinity, in half widths, right positive, and
   * how many times as far away as the nearest things in the picture something stays where it is. What is
   * nearer moves the other way. */
  float screen_shift[2];
  float screen_distance;
  uint64_t cookie; /* handed back with the picture that was drawn with these eyes */
} BotoN64View;

typedef struct
{
  uint64_t cookie;
  uint32_t width, height;
  VkFormat format;
  int stereo;      /* what it was drawn as: BOTO_N64_FLAT also when there was no 3D to draw */
  VkImage eyes[2]; /* the flat picture in [0]; submitted, in SHADER_READ_ONLY_OPTIMAL */
  VkImage hud;     /* null: none, or the same as before */
  uint32_t hud_width, hud_height;
  int hud_visible;
} BotoN64Picture;

/* RT64's two display threads call these, also between two calls of boto_n64_run_frame: one draws both
 * eyes, the other the flat picture, never both at once. Neither may wait for the thread that calls
 * boto_n64_run_frame and boto_n64_close, which wait for them when a game ends. */
typedef struct
{
  void* user;
  /* In stereo it waits for the next refresh, otherwise not. 0: skip it. */
  int (*begin_frame)(void* user, BotoN64View* view);
  /* The images stay as they are until the third picture after this one. Null when a game ends, from
   * one more thread: they are about to go, so return once none is in use. */
  void (*picture)(void* user, const BotoN64Picture* picture);
} BotoN64Video;

typedef struct BotoN64 BotoN64;

/* rom: any byte order, copied. save_dir: this game's saves, made if it isn't there; nothing is written
 * anywhere else. One game at a time. Null: `error` says why. Without `vulkan` the game runs with no
 * picture. */
BotoN64* boto_n64_open(const BotoN64Host* host, const BotoN64Vulkan* vulkan, const BotoN64Video* video,
                       const void* rom, size_t rom_size, const char* save_dir, char* error,
                       size_t error_size);
/* Runs to the next vertical interrupt, as fast as it can: the caller paces. 0: the game has
 * stopped. Always from the same thread. */
int boto_n64_run_frame(BotoN64* n64);

/* What boto_n64_load_state says. */
enum
{
  BOTO_N64_STATE_LOADED = 0,
  BOTO_N64_STATE_DAMAGED = 1,
  BOTO_N64_STATE_OTHER_VERSION = 2,
  BOTO_N64_STATE_OTHER_GAME = 3, /* another revision or a hack is another game */
  BOTO_N64_STATE_NOT_NOW = 4     /* the game hangs or has ended */
};
/* All of the console between two calls of boto_n64_run_frame, which these come between, on the same
 * thread. The game's own saves are not in it: they stay as they are. The game may run on by a frame
 * first, also to get to its first one after boto_n64_open. */

/* How many bytes a state has, or 0 if none can be saved now. It is written when `size` is enough:
 * a first call with null and 0 only asks. */
size_t boto_n64_save_state(BotoN64* n64, void* state, size_t size);
/* Anything but BOTO_N64_STATE_LOADED: the game goes on as if nothing was asked. */
int boto_n64_load_state(BotoN64* n64, const void* state, size_t size);
/* The console's reset button: the game starts again within a second. 0: not now. */
int boto_n64_reset(BotoN64* n64);

/* A GameShark line: 8 and 4 hex digits. */
typedef struct
{
  uint32_t address;
  uint32_t value;
} BotoN64Code;
typedef struct
{
  const BotoN64Code* codes;
  size_t count;
} BotoN64Cheat;
/* The player's cheats that are on, in place of those of the call before. Also right after
 * boto_n64_open, and between two calls of boto_n64_run_frame, on the same thread. They write from the
 * next vertical interrupt on, a second after the game's start or reset at the earliest (F0 and F1 lines
 * only then, at once). A cheat that is no longer there has what it wrote over put back. A state has
 * what is in the console's memory, not which cheats were on. 0: not now. */
int boto_n64_set_cheats(BotoN64* n64, const BotoN64Cheat* cheats, size_t count);

/* The console's memory between two calls of boto_n64_run_frame, in words of this machine's byte
 * order: a byte of the console is at its address with the lowest two bits turned over. */
const void* boto_n64_memory(BotoN64* n64, size_t* size);

/* Why the game stopped by itself, or null. */
const char* boto_n64_error(const BotoN64* n64);
double boto_n64_frame_rate(const BotoN64* n64); /* 60 or 50 */
void boto_n64_close(BotoN64* n64);              /* at any time; the saves are on disk after it */
int boto_n64_api(void);

#ifdef __cplusplus
}
#endif

#endif
