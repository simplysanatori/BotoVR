/* Copyright 2026 Boto VR
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The one interface between Boto VR and its Wii U part (libboto-wiiu: Cemu, from WatermelonU). It is a
 * library of its own with only these names visible. Plain C, no types of either side. */

#ifndef BOTO_WIIU_H
#define BOTO_WIIU_H

#include <stddef.h>
#include <stdint.h>
#include <vulkan/vulkan_core.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BOTO_WIIU_API 6

/* The two screens. */
enum
{
  BOTO_WIIU_TV = 0,
  BOTO_WIIU_GAMEPAD = 1
};

enum
{
  BOTO_WIIU_A = 1 << 0, BOTO_WIIU_B = 1 << 1, BOTO_WIIU_X = 1 << 2, BOTO_WIIU_Y = 1 << 3,
  BOTO_WIIU_L = 1 << 4, BOTO_WIIU_R = 1 << 5, BOTO_WIIU_ZL = 1 << 6, BOTO_WIIU_ZR = 1 << 7,
  BOTO_WIIU_PLUS = 1 << 8, BOTO_WIIU_MINUS = 1 << 9, BOTO_WIIU_HOME = 1 << 10,
  BOTO_WIIU_UP = 1 << 11, BOTO_WIIU_DOWN = 1 << 12, BOTO_WIIU_LEFT = 1 << 13, BOTO_WIIU_RIGHT = 1 << 14,
  BOTO_WIIU_STICK_L = 1 << 15, BOTO_WIIU_STICK_R = 1 << 16
};

typedef struct
{
  uint32_t buttons;
  float left_x, left_y, right_x, right_y; /* -1 to 1, right and up positive */
  /* The rest is the GamePad's only. */
  int touching;
  float touch_x, touch_y; /* 0 to 1 over its picture, from the upper left */
  /* As SDL's: seen by the player with the GamePad flat, x is right, y up out of its screen, and z towards
   * them. A turn is positive counter-clockwise round its axis. At rest, accel is 1 upwards. */
  int has_motion;
  float gyro[3];  /* radians a second */
  float accel[3]; /* in g */
} BotoWiiUPad;

#define BOTO_WIIU_PLAYERS 5 /* 0 is the GamePad, the others Pro Controllers */

/* All of these come from the library's own threads, at any time between boto_wiiu_open and the return
 * of boto_wiiu_close. None may wait for the thread that calls those two. */
typedef struct
{
  void* user;
  void (*log)(void* user, int level, const char* text); /* 1 error, 3 info */
  /* 48000 Hz, a little at a time. The GamePad has a sound of its own. */
  void (*audio)(void* user, int screen, const int16_t* stereo, size_t frames);
  /* About once a millisecond and player. 0: nothing plugged in. */
  int (*read_pad)(void* user, int player, BotoWiiUPad* pad);
  void (*rumble)(void* user, int player, int on);
} BotoWiiUHost;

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
} BotoWiiUVulkan;

typedef struct
{
  int screen;
  VkImage image; /* submitted, in SHADER_READ_ONLY_OPTIMAL; it goes back that way */
  uint32_t width, height;
  VkFormat format; /* VK_FORMAT_R8G8B8A8_UNORM */
  uint32_t layers; /* 1: for both eyes. 2: the left eye's, and the right eye's */
} BotoWiiUPicture;

/* 3D, for games that only know one picture. */
enum
{
  BOTO_WIIU_3D_OFF = 0,
  BOTO_WIIU_3D_GEOMETRY = 1, /* everything in perspective is drawn for each eye */
  BOTO_WIIU_3D_DEPTH = 2 /* the right picture is made from the left one and its depth buffer */
};
typedef struct
{
  int mode;
  float shift[2]; /* of the left and the right picture at infinity, in halves of its width */
  float distance; /* of the screen, in distances to the nearest thing in the picture */
} BotoWiiU3D;

/* How finely the TV's picture is drawn around the point of it that the player looks at. */
typedef struct
{
  int on;
  float centre[2]; /* 0 to 1, from the upper left. It can be outside */
  float inner, middle; /* two rings, in halves of the picture's width. Full detail up to the inner one */
  uint8_t middle_rate, outer_rate; /* log2(width) << 2 | log2(height) of the pixels that are drawn as one */
} BotoWiiUFoveation;

typedef struct
{
  void* user;
  uint32_t width[2], height[2]; /* of the pictures, for each screen */
  /* The image stays as it is until the second picture of that screen after this one. A null image: that
   * screen's images are about to go, so return once none is in use. */
  void (*picture)(void* user, const BotoWiiUPicture* picture);
  BotoWiiU3D stereo; /* to start with */
  /* The size of a texel of a shading rate attachment, if boto_wiiu_set_foveation is to do something in this
   * game: the device has VK_KHR_fragment_shading_rate on, with attachments. Otherwise 0. */
  uint32_t shading_rate_texel[2];
} BotoWiiUVideo;

/* Folders. They count from the first boto_wiiu_open on, for as long as the program runs. */
typedef struct
{
  const char* data;  /* what comes with the library: gameProfiles and resources */
  const char* user;  /* the saves, in mlc01, and the settings */
  const char* cache; /* shaders */
} BotoWiiUFolders;

/* What a game's file says about it. */
#define BOTO_WIIU_ICON 128 /* pixels each way */
typedef struct
{
  uint64_t title_id;
  uint32_t version;       /* with the update that is in the file */
  uint32_t region;        /* 1 Japan, 2 America, 4 Europe, 0x10 China, 0x20 Korea, 0x40 Taiwan; or several */
  int has_extra_content;
  char product_code[32];  /* WUP-P-ARDE */
  char company_code[8];
  char name[256], publisher[256]; /* UTF-8, in English where there is one */
  int has_icon;
  uint8_t icon[BOTO_WIIU_ICON * BOTO_WIIU_ICON * 4]; /* RGBA, from the upper left */
} BotoWiiUInfo;

typedef struct BotoWiiU BotoWiiU;

/* A graphic pack of Cemu, from the graphicPacks folder in the user folder: a resolution, 60 pictures a
 * second, a fix. Everything is UTF-8 and valid until the callback returns. */
typedef struct
{
  const char* name; /* "Resolution"; "" where the pack has one list without a name */
  const char* const* options;
  int option_count;
  int chosen;
} BotoWiiUPackChoice;

typedef struct
{
  const char* id; /* for boto_wiiu_set_pack */
  const char* path; /* "Mario Kart 8/Graphics" */
  const char* name;
  const char* description; /* several lines */
  int on;
  /* What can be chosen now. It depends on the other choices. */
  const BotoWiiUPackChoice* choices;
  int choice_count;
} BotoWiiUPack;

#pragma GCC visibility push(default)

/* Of a .wua. Any thread, also while a game runs. 0: it is none, or no game is in it. */
int boto_wiiu_info(const char* path, BotoWiiUInfo* info);

/* The packs for a title, by their path. Any thread, also while a game runs. `folders` counts as in
 * boto_wiiu_open. */
void boto_wiiu_packs(const BotoWiiUFolders* folders, uint64_t title_id, void* user,
                     void (*pack)(void* user, const BotoWiiUPack* pack));
/* For the title's next start, and saved. `choice` null: on or off. Otherwise `option` of that list. 0: no such
 * pack or option. */
int boto_wiiu_set_pack(const BotoWiiUFolders* folders, uint64_t title_id, const char* id, int on,
                       const char* choice, const char* option);

/* One game at a time. path: a .wua, .wud, .wux, .rpx or a game's folder. The game then runs by itself, at
 * its own speed. Null: `error` says why. */
BotoWiiU* boto_wiiu_open(const BotoWiiUHost* host, const BotoWiiUVulkan* vulkan,
                         const BotoWiiUVideo* video, const BotoWiiUFolders* folders, const char* path,
                         char* error, size_t error_size);
void boto_wiiu_pause(BotoWiiU* wiiu, int paused);
/* Fast forward: how fast the console runs, in percent, 10 to 1000. Each game starts at 100. The sound
 * comes that much faster. Any thread. */
void boto_wiiu_speed(BotoWiiU* wiiu, int percent);
/* From the next picture on. Any thread. Only in a game that was started with one of the two:
 * its shaders are made for them. */
void boto_wiiu_set_3d(BotoWiiU* wiiu, const BotoWiiU3D* stereo);
/* From the next picture on. Any thread. Until the first one, all of it is in full detail. */
void boto_wiiu_set_foveation(BotoWiiU* wiiu, const BotoWiiUFoveation* foveation);
/* 0: the game has ended by itself. */
int boto_wiiu_running(const BotoWiiU* wiiu);
/* Why it ended, or null. Stays valid until boto_wiiu_close. */
const char* boto_wiiu_error(const BotoWiiU* wiiu);
void boto_wiiu_close(BotoWiiU* wiiu); /* at any time; the saves are on disk after it */
int boto_wiiu_api(void);

#pragma GCC visibility pop

#ifdef __cplusplus
}
#endif

#endif
