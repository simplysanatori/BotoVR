// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2025 lsfg-vk
// SPDX-License-Identifier: GPL-3.0-or-later

// Lossless Scaling frame generation (LSFG) for Vulkan, adapted from Peanuts Native / Eden /
// lsfg-vk. The shaders are read at run time from the user's own Lossless.dll: never bundled.
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    LSFG_OK = 0,
    LSFG_NOT_INSTALLED = 1,
    LSFG_UNREADABLE = 2,
    LSFG_NOT_PE = 3,
    LSFG_MISSING_SHADERS = 4,
    LSFG_TRANSLATION_FAILED = 5,
};

enum {
    LSFG_SH_MIPMAPS = 255,
    LSFG_SH_GENERATE = 256,
    LSFG_NATIVE_FP16_OFFSET = 49,
    LSFG_NMODULES = 25,
};

// Performance shader set: mipmaps 255, generate 256, alpha 290..293, beta 298..302,
// gamma 280, 282..285, delta 280, 286..289, 281, 294..297.
typedef struct {
    uint32_t id;
    uint32_t nwords;
    uint32_t* words;
} lsfg_module;

typedef struct {
    int n;
    lsfg_module m[LSFG_NMODULES];
} lsfg_modules;

int lsfg_dll_load(const char* path, lsfg_modules* out);
int lsfg_dll_validate(const char* path);
void lsfg_modules_free(lsfg_modules* m);
const lsfg_module* lsfg_module_get(const lsfg_modules* m, uint32_t id);
const char* lsfg_status_name(int status);

#ifdef VK_VERSION_1_0
enum {
    LSFG_MAX_GENERATIONS = 3,
    LSFG_GENERATION_SLOTS = LSFG_MAX_GENERATIONS * (LSFG_MAX_GENERATIONS + 1) / 2,
};

typedef struct {
    VkDevice device;
    VkQueue queue;
    uint32_t queue_family;
    VkDeviceSize ubo_align;
    VkPhysicalDeviceMemoryProperties mem_props;
    PFN_vkGetDeviceProcAddr get_device_proc_addr;
    VkResult (*queue_submit)(VkQueue queue, const VkSubmitInfo* info, VkFence fence, void* user);
    void (*log_msg)(int is_error, const char* msg, void* user);
    void* user;
} lsfg_vk_ctx;

typedef struct lsfg_chain lsfg_chain;

// Creates the Vulkan compute chain for RGBA8 UNORM frames of extent `ext`.
// `out_views[g]` are RGBA8 UNORM storage image views that `lsfg_chain_generate` writes into
// (expected to be in VK_IMAGE_LAYOUT_GENERAL during generation).
lsfg_chain* lsfg_chain_new(const lsfg_vk_ctx* ctx, const lsfg_modules* mods, VkExtent2D ext,
                           float flow_scale, VkImageView out_views[LSFG_MAX_GENERATIONS]);
void lsfg_chain_free(lsfg_chain* c);
VkImage lsfg_chain_input(lsfg_chain* c, uint64_t count);
void lsfg_chain_shared(lsfg_chain* c, VkCommandBuffer cb, uint64_t count);
void lsfg_chain_generate(lsfg_chain* c, VkCommandBuffer cb, uint64_t count, size_t ngen,
                         size_t gen);
#endif

#ifdef __cplusplus
}
#endif
