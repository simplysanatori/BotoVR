/* Copyright 2026 Boto VR
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * mupen64plus-core with its plugins inside. The core and rsp-hle find functions by name in a "library
 * handle"; here a handle is a table of the functions that are linked in, so nothing is opened. */

#include "boto_core.h"

#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

#define M64P_CORE_PROTOTYPES 1
#include "api/callbacks.h"
#include "api/config.h"
#include "api/m64p_common.h"
#include "api/m64p_config.h"
#include "api/m64p_frontend.h"
#include "api/vidext.h"
#include "device/device.h"
#include "device/rcp/vi/vi_controller.h"
#include "main/eventloop.h"
#include "main/main.h"
#include "main/rom.h"
#include "main/savestates.h"
#include "main/screenshot.h"
#include "osal/dynamiclib.h"
#include "osal/files.h"

jmp_buf boto_core_escape;
static const char* s_why;
static int s_interrupts; /* vertical ones since the last frame ended */

typedef struct
{
  const char* name;
  m64p_function function;
} Symbol;
#define SYMBOL(name, function) {name, (m64p_function)(function)}

/* The core's plugin.c and rsp-hle's plugin.c both call this. */
m64p_function osal_dynlib_getproc(m64p_dynlib_handle handle, const char* name)
{
  const Symbol* s;
  for (s = (const Symbol*)handle; s != NULL && s->name != NULL; s++)
    if (strcmp(s->name, name) == 0)
      return s->function;
  return NULL;
}

/* rsp-hle can load a second RSP plugin. Not here. */
m64p_error osal_dynlib_open(m64p_dynlib_handle* handle, const char* path)
{
  (void)path;
  *handle = NULL;
  return M64ERR_INPUT_NOT_FOUND;
}
m64p_error osal_dynlib_close(m64p_dynlib_handle handle)
{
  (void)handle;
  return M64ERR_SUCCESS;
}

static void nothing(void) {}
static void nothing_2(int a, int b) { (void)a; (void)b; }
static void nothing_int(int a) { (void)a; }
static int yes(void) { return 1; }

/* Picture */

static m64p_error gfx_version(m64p_plugin_type* type, int* version, int* api, const char** name, int* caps)
{
  (void)version;
  (void)name;
  (void)caps;
  *type = M64PLUGIN_GFX;
  *api = 0x020200;
  return M64ERR_SUCCESS;
}
static void gfx_read_screen(void* dest, int* width, int* height, int front)
{
  (void)dest;
  (void)front;
  *width = 0;
  *height = 0;
}
static void gfx_callback(void (*callback)(int)) { (void)callback; }
static void gfx_fb_read(unsigned int address) { (void)address; }
static void gfx_fb_write(unsigned int address, unsigned int size) { (void)address; (void)size; }
static void gfx_fb_info(void* info) { (void)info; }

static const Symbol s_gfx[] = {SYMBOL("PluginGetVersion", gfx_version),
                               SYMBOL("InitiateGFX", boto_host_video_open),
                               SYMBOL("ProcessDList", boto_host_dlist),
                               SYMBOL("ProcessRDPList", boto_host_rdplist),
                               SYMBOL("UpdateScreen", boto_host_vi),
                               SYMBOL("RomOpen", yes),
                               SYMBOL("RomClosed", nothing), /* run() closes it */
                               SYMBOL("ChangeWindow", nothing),
                               SYMBOL("MoveScreen", nothing_2),
                               SYMBOL("ShowCFB", nothing),
                               SYMBOL("ViStatusChanged", nothing),
                               SYMBOL("ViWidthChanged", nothing),
                               SYMBOL("ReadScreen2", gfx_read_screen),
                               SYMBOL("SetRenderingCallback", gfx_callback),
                               SYMBOL("ResizeVideoOutput", nothing_2),
                               SYMBOL("FBRead", gfx_fb_read),
                               SYMBOL("FBWrite", gfx_fb_write),
                               SYMBOL("FBGetFrameBufferInfo", gfx_fb_info),
                               SYMBOL("SDL_KeyDown", nothing_2),
                               SYMBOL("SDL_KeyUp", nothing_2),
                               SYMBOL("MouseMove", nothing_2),
                               SYMBOL("MouseButton", nothing_2),
                               {NULL, NULL}};

/* Sound */

static AUDIO_INFO s_audio;
static uint32_t s_rate;

static m64p_error audio_version(m64p_plugin_type* type, int* version, int* api, const char** name, int* caps)
{
  (void)version;
  (void)name;
  (void)caps;
  *type = M64PLUGIN_AUDIO;
  *api = 0x020000;
  return M64ERR_SUCCESS;
}
static int audio_open(AUDIO_INFO info)
{
  s_audio = info;
  s_rate = 32000;
  return 1;
}
static void audio_rate(int system)
{
  s_rate = vi_clock_from_tv_standard((m64p_system_type)system) / (*s_audio.AI_DACRATE_REG + 1);
}
static void audio_samples(void)
{
  const uint32_t address = *s_audio.AI_DRAM_ADDR_REG & 0xfffff8;
  uint32_t size = *s_audio.AI_LEN_REG & 0x3fff8;
  if (address >= g_dev.rdram.dram_size)
    return;
  if (size > g_dev.rdram.dram_size - address)
    size = (uint32_t)g_dev.rdram.dram_size - address;
  boto_host_audio((const uint32_t*)(s_audio.RDRAM + address), size / 4, s_rate);
}
static int audio_level(void) { return 100; }
static const char* audio_text(void) { return "100%"; }

static const Symbol s_audio_plugin[] = {
    SYMBOL("PluginGetVersion", audio_version), SYMBOL("AiDacrateChanged", audio_rate),
    SYMBOL("AiLenChanged", audio_samples),     SYMBOL("InitiateAudio", audio_open),
    SYMBOL("ProcessAList", nothing),           SYMBOL("RomOpen", yes),
    SYMBOL("RomClosed", nothing),              SYMBOL("SetSpeedFactor", nothing_int),
    SYMBOL("VolumeUp", nothing),               SYMBOL("VolumeDown", nothing),
    SYMBOL("VolumeGetLevel", audio_level),     SYMBOL("VolumeSetLevel", nothing_int),
    SYMBOL("VolumeMute", nothing),             SYMBOL("VolumeGetString", audio_text),
    {NULL, NULL}};

/* Pads */

static CONTROL* s_pads;

static m64p_error input_version(m64p_plugin_type* type, int* version, int* api, const char** name, int* caps)
{
  (void)version;
  (void)name;
  (void)caps;
  *type = M64PLUGIN_INPUT;
  *api = 0x020101;
  return M64ERR_SUCCESS;
}
static void input_open(CONTROL_INFO info)
{
  /* A pad has one slot. A game that can only save on a controller pak gets that, any other one that
   * knows rumble gets the rumble pak. */
  const int pak_saves =
      ROM_SETTINGS.savetype == SAVETYPE_CONTROLLER_PAK || ROM_SETTINGS.savetype == SAVETYPE_NONE;
  int plugin = PLUGIN_NONE;
  int i;
  if (ROM_SETTINGS.mempak && (pak_saves || !ROM_SETTINGS.rumble))
    plugin = PLUGIN_MEMPAK;
  else if (ROM_SETTINGS.rumble)
    plugin = PLUGIN_RUMBLE_PAK;
  s_pads = info.Controls;
  for (i = 0; i < 4; i++)
  {
    uint32_t keys;
    s_pads[i].Present = boto_host_pad(i, &keys);
    s_pads[i].RawData = 0;
    s_pads[i].Plugin = plugin;
    s_pads[i].Type = CONT_TYPE_STANDARD;
  }
}
static void input_keys(int port, BUTTONS* keys)
{
  uint32_t value = 0;
  s_pads[port].Present = boto_host_pad(port, &value);
  keys->Value = value;
}
static void input_command(int port, unsigned char* command)
{
  /* From the core's own rumble pak: a write to 0xc000 of all ones or all zeros. Null: the end of a
   * round of commands. */
  if (command != NULL && command[2] == 0x03 && command[3] == 0xc0)
    boto_host_rumble(port, command[5] != 0);
}
static void input_read(int port, unsigned char* command) { (void)port; (void)command; }

static const Symbol s_input[] = {
    SYMBOL("PluginGetVersion", input_version), SYMBOL("ControllerCommand", input_command),
    SYMBOL("GetKeys", input_keys),             SYMBOL("InitiateControllers", input_open),
    SYMBOL("ReadController", input_read),      SYMBOL("RomOpen", yes),
    SYMBOL("RomClosed", nothing),              SYMBOL("SDL_KeyDown", nothing_2),
    SYMBOL("SDL_KeyUp", nothing_2),            SYMBOL("RenderCallback", nothing),
    {NULL, NULL}};

/* rsp-hle: its plugin.c is compiled with hle_ in front of these names, which the core has too. */

m64p_error hle_PluginStartup(m64p_dynlib_handle, void*, void (*)(void*, int, const char*));
m64p_error hle_PluginShutdown(void);
m64p_error hle_PluginGetVersion(m64p_plugin_type*, int*, int*, const char**, int*);
unsigned int hle_DoRspCycles(unsigned int);
void hle_InitiateRSP(RSP_INFO, unsigned int*);
void hle_RomClosed(void);

static const Symbol s_rsp[] = {SYMBOL("PluginGetVersion", hle_PluginGetVersion),
                               SYMBOL("DoRspCycles", hle_DoRspCycles),
                               SYMBOL("InitiateRSP", hle_InitiateRSP),
                               SYMBOL("RomClosed", hle_RomClosed),
                               {NULL, NULL}};

static const Symbol s_core[] = {SYMBOL("CoreGetAPIVersions", CoreGetAPIVersions),
                                SYMBOL("CoreDoCommand", CoreDoCommand),
                                SYMBOL("ConfigOpenSection", ConfigOpenSection),
                                SYMBOL("ConfigDeleteSection", ConfigDeleteSection),
                                SYMBOL("ConfigSetParameter", ConfigSetParameter),
                                SYMBOL("ConfigGetParameter", ConfigGetParameter),
                                SYMBOL("ConfigSetDefaultInt", ConfigSetDefaultInt),
                                SYMBOL("ConfigSetDefaultFloat", ConfigSetDefaultFloat),
                                SYMBOL("ConfigSetDefaultBool", ConfigSetDefaultBool),
                                SYMBOL("ConfigSetDefaultString", ConfigSetDefaultString),
                                SYMBOL("ConfigGetParamInt", ConfigGetParamInt),
                                SYMBOL("ConfigGetParamFloat", ConfigGetParamFloat),
                                SYMBOL("ConfigGetParamBool", ConfigGetParamBool),
                                SYMBOL("ConfigGetParamString", ConfigGetParamString),
                                {NULL, NULL}};

/* Instead of the core's eventloop.c, screenshot.c and vidext.c: keyboard and joystick commands,
 * pictures on disk and a window are Boto VR's. */

int event_set_core_defaults(void) { return 1; }
void event_initialize(void) {}
void event_sdl_keydown(int key, int mod) { (void)key; (void)mod; }
void event_sdl_keyup(int key, int mod) { (void)key; (void)mod; }
void event_mouse_move(int x, int y) { (void)x; (void)y; }
void event_mouse_button(int left, int right) { (void)left; (void)right; }
int event_gameshark_active(void) { return 0; }
void event_set_gameshark(int active) { (void)active; }
void ScreenshotRomOpen(void) {}
void TakeScreenshot(int frame) { (void)frame; }
int VidExt_InFullscreenMode(void) { return 0; }
int VidExt_VideoRunning(void) { return 0; }
m64p_error OverrideVideoFunctions(m64p_video_extension_functions* functions)
{
  (void)functions;
  return M64ERR_UNSUPPORTED;
}

/* The game */

extern const char boto_n64_games[], boto_n64_games_end[]; /* games.S */

FILE* boto_core_games(void)
{
  const size_t size = (size_t)(boto_n64_games_end - boto_n64_games);
#ifdef _WIN32
  /* No fmemopen: a file of its own that goes when it is closed. */
  wchar_t folder[MAX_PATH], name[MAX_PATH];
  FILE* file;
  if (GetTempPathW(MAX_PATH, folder) == 0 || GetTempFileNameW(folder, L"n64", 0, name) == 0 ||
      (file = _wfopen(name, L"w+bD")) == NULL)
    return NULL;
  fwrite(boto_n64_games, 1, size, file);
  rewind(file);
  return file;
#else
  return fmemopen((void*)boto_n64_games, size, "rb");
#endif
}

static void debug_message(void* context, int level, const char* text)
{
  (void)context;
  if (level <= M64MSG_STATUS)
    boto_host_log(level < M64MSG_INFO ? level : M64MSG_INFO, text);
}

static void state_changed(void* context, m64p_core_param what, int value)
{
  (void)context;
  if (what == M64CORE_EMU_STATE && value == M64EMU_RUNNING)
    boto_host_started((int)vi_expected_refresh_rate_from_tv_standard(ROM_PARAMS.systemtype));
}

void boto_core_vi(void)
{
  s_interrupts++;
}

void boto_core_interrupt_done(int whole)
{
  /* The RSP is done within one frame. Should it hang, the game's time goes on all the same. */
  if (s_interrupts == 0 || (!whole && s_interrupts < 2))
    return;
  s_interrupts = 0;
  boto_host_frame(whole);
}

size_t boto_core_state_size(void)
{
  return savestates_memory_size();
}

void boto_core_state_save(void* state)
{
  savestates_save_memory(state);
}

int boto_core_state_check(const void* state, size_t size)
{
  return savestates_check_memory(state, size);
}

void boto_core_state_load(void* state)
{
  savestates_load_memory(state);
  cheat_forget_old_values(&g_cheat_ctx);
  /* A state is from a game that runs: it is not at its start, where the F0 and F1 codes are for. */
  g_gs_vi_counter = 60;
}

const void* boto_core_memory(size_t* size)
{
  *size = g_dev.rdram.dram_size;
  return g_dev.rdram.dram;
}

void boto_core_reset(void)
{
  /* The game is told, and has half a second until the reset. Not twice at once. */
  if (get_event(&g_dev.r4300.cp0.q, NMI_INT) == NULL)
    main_reset(0);
}

int boto_core_cheat_add(const char* name, const m64p_cheat_code* codes, int count)
{
  return cheat_add_new(&g_cheat_ctx, name, (m64p_cheat_code*)codes, count);
}

void boto_core_cheat_set(const char* name, int on)
{
  cheat_set_enabled(&g_cheat_ctx, name, on);
}

void boto_core_stop(const char* why)
{
  if (s_why == NULL)
    s_why = why;
  main_stop();
}

void boto_core_interrupt(void)
{
  /* The interpreter looks at it before every instruction, the recompiler at every interrupt. */
  __atomic_store_n(r4300_stop(&g_dev.r4300), 1, __ATOMIC_RELAXED);
}

void boto_core_crashed(const char* why)
{
  char text[128];
  snprintf(text, sizeof(text), "mupen64plus: %s", why);
  boto_host_log(M64MSG_ERROR, text);
  if (s_why == NULL)
    s_why = "The game has crashed.";
  longjmp(boto_core_escape, 1);
}

static const char* run(const void* rom, size_t rom_size, const char* save_dir)
{
  m64p_handle config;
  m64p_error e;
  int value;

  if (ConfigOpenSection("Core", &config) != M64ERR_SUCCESS)
    return "The game could not start.";
  value = 0;
  ConfigSetParameter(config, "OnScreenDisplay", M64TYPE_BOOL, &value);
#if defined(DYNAREC)
  value = 2;
#else
  value = 1; /* the cached interpreter */
#endif
  ConfigSetParameter(config, "R4300Emulator", M64TYPE_INT, &value);
  ConfigSetParameter(config, "SaveSRAMPath", M64TYPE_STRING, save_dir);
  ConfigSetParameter(config, "SaveStatePath", M64TYPE_STRING, save_dir);

  e = CoreDoCommand(M64CMD_ROM_OPEN, (int)rom_size, (void*)rom);
  if (e != M64ERR_SUCCESS)
    return e == M64ERR_NO_MEMORY ? "There is not enough memory to start the game." :
                                   "This is not a Nintendo 64 game.";

  if (CoreAttachPlugin(M64PLUGIN_GFX, (m64p_dynlib_handle)s_gfx) != M64ERR_SUCCESS ||
      CoreAttachPlugin(M64PLUGIN_AUDIO, (m64p_dynlib_handle)s_audio_plugin) != M64ERR_SUCCESS ||
      CoreAttachPlugin(M64PLUGIN_INPUT, (m64p_dynlib_handle)s_input) != M64ERR_SUCCESS ||
      hle_PluginStartup((m64p_dynlib_handle)s_core, NULL, debug_message) != M64ERR_SUCCESS ||
      CoreAttachPlugin(M64PLUGIN_RSP, (m64p_dynlib_handle)s_rsp) != M64ERR_SUCCESS)
    e = M64ERR_PLUGIN_FAIL;
  else
    e = CoreDoCommand(M64CMD_EXECUTE, 0, NULL);

  CoreDetachPlugin(M64PLUGIN_RSP);
  CoreDetachPlugin(M64PLUGIN_INPUT);
  CoreDetachPlugin(M64PLUGIN_AUDIO);
  boto_host_video_close();
  CoreDetachPlugin(M64PLUGIN_GFX);
  hle_PluginShutdown();
  CoreDoCommand(M64CMD_ROM_CLOSE, 0, NULL);
  return e == M64ERR_SUCCESS ? NULL : "The game could not start.";
}

const char* boto_core_run(const void* rom, size_t rom_size, const char* save_dir)
{
  const char* why;
  s_why = NULL;
  s_interrupts = 0;
#ifdef _WIN32
  /* A folder that can't be written to shows at the first save. */
  if (osal_mkdirp(save_dir, 0700) != 0)
#else
  if (osal_mkdirp(save_dir, 0700) != 0 || access(save_dir, W_OK | X_OK) != 0)
#endif
    return "The save folder can't be written to.";
  if (CoreStartup(0x020102, save_dir, NULL, NULL, debug_message, NULL, state_changed) != M64ERR_SUCCESS)
  {
    ConfigShutdown(); /* or the next start finds it open */
    return "There is not enough memory to start the game.";
  }
  why = run(rom, rom_size, save_dir);
  CoreShutdown();
  return s_why != NULL ? s_why : why;
}
