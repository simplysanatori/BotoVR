// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2025 lsfg-vk
// SPDX-License-Identifier: GPL-3.0-or-later

// Adapted from Peanuts Native / Eden (src/video_core/renderer_vulkan/present/lsfg_*.cpp):
// Vulkan compute pipeline chain for Lossless Scaling frame generation (performance FP16 set).
// Portable across Linux x86_64/ARM64 and Android ARM64 using per-device Vulkan function pointers.
#include <vulkan/vulkan.h>

#include "VideoCommon/VR/LSFG/lsfg.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LSFG_FORMAT VK_FORMAT_R8G8B8A8_UNORM
#define LSFG_FLOW_FORMAT VK_FORMAT_R8_UNORM
#define LSFG_MOTION_FORMAT VK_FORMAT_R16G16B16A16_SFLOAT

enum {
    HIST = 3,
    MIPS = 7,
    ALPHA_STAGES = 4,
    BETA_STAGES = 5,
    BETA_OUTPUTS = 6,
    GAMMA_STAGES = 5,
    DELTA_STAGES = 10,
    DELTA_N = 3,
    FIRST_DELTA_LEVEL = 4,
    MAX_IMAGES = 192,
    MAX_UBO = 48,
    DESCRIPTORS_PER_TYPE = 4096,
    FIXED_SETS = 64,
    SETS_PER_SLOT = 112,
};

typedef struct {
    VkImage img;
    VkDeviceMemory mem;
    VkImageView view;
    VkExtent2D ext;
    VkFormat fmt;
} limg;

typedef struct {
    VkDescriptorSetLayout dsl;
    VkPipelineLayout pl;
    VkPipeline pipe;
} lpass;

typedef struct {
    struct {
        float ts;
        int fi, fis;
    } key;
    VkDeviceSize off;
} lubo;

#define LSFG_VK_FNS(X)                                                                             \
    X(vkCreateImage)                                                                               \
    X(vkDestroyImage)                                                                              \
    X(vkGetImageMemoryRequirements)                                                                \
    X(vkAllocateMemory)                                                                            \
    X(vkFreeMemory)                                                                                \
    X(vkBindImageMemory)                                                                           \
    X(vkCreateImageView)                                                                           \
    X(vkDestroyImageView)                                                                          \
    X(vkCreateSampler)                                                                             \
    X(vkDestroySampler)                                                                            \
    X(vkCreateBuffer)                                                                              \
    X(vkDestroyBuffer)                                                                             \
    X(vkGetBufferMemoryRequirements)                                                               \
    X(vkBindBufferMemory)                                                                          \
    X(vkMapMemory)                                                                                 \
    X(vkCreateDescriptorPool)                                                                      \
    X(vkDestroyDescriptorPool)                                                                     \
    X(vkCreateDescriptorSetLayout)                                                                 \
    X(vkDestroyDescriptorSetLayout)                                                                \
    X(vkAllocateDescriptorSets)                                                                    \
    X(vkUpdateDescriptorSets)                                                                      \
    X(vkCreatePipelineLayout)                                                                      \
    X(vkDestroyPipelineLayout)                                                                     \
    X(vkCreateShaderModule)                                                                        \
    X(vkDestroyShaderModule)                                                                       \
    X(vkCreateComputePipelines)                                                                    \
    X(vkDestroyPipeline)                                                                           \
    X(vkCreateCommandPool)                                                                         \
    X(vkDestroyCommandPool)                                                                        \
    X(vkAllocateCommandBuffers)                                                                    \
    X(vkBeginCommandBuffer)                                                                        \
    X(vkEndCommandBuffer)                                                                          \
    X(vkQueueSubmit)                                                                               \
    X(vkCreateFence)                                                                               \
    X(vkWaitForFences)                                                                             \
    X(vkDestroyFence)                                                                              \
    X(vkCmdPipelineBarrier)                                                                        \
    X(vkCmdBindPipeline)                                                                           \
    X(vkCmdBindDescriptorSets)                                                                     \
    X(vkCmdDispatch)

typedef struct {
#define DECL_FN(f) PFN_##f f;
    LSFG_VK_FNS(DECL_FN)
#undef DECL_FN
} lsfg_vk_fns;

struct lsfg_chain {
    lsfg_vk_ctx ctx;
    lsfg_vk_fns vk;
    int bad;
    VkDescriptorPool pool;
    VkCommandPool cpool;
    VkSampler samp, samp_border, samp_edge;
    VkBuffer ubuf;
    VkDeviceMemory umem;
    uint8_t* umap;
    VkDeviceSize ustride;
    lubo ubo[MAX_UBO];
    int nubo;
    limg imgs[MAX_IMAGES];
    int nimg;
    limg* frames[2];
    // mipmaps
    lpass mip_pass;
    VkDescriptorSet mip_sets[2];
    VkExtent2D flow_ext;
    limg* mip[MIPS];
    // alpha
    lpass alpha_pass[ALPHA_STAGES];
    struct lsfg_alpha_level {
        limg *input, *t1, *t2, *t3[2], *out[HIST][2];
        VkDescriptorSet sets[ALPHA_STAGES - 1], last[HIST];
    } alpha[MIPS];
    // beta
    lpass beta_pass[BETA_STAGES];
    VkDescriptorSet beta_first[HIST], beta_sets[BETA_STAGES - 1];
    limg *beta_t1[2], *beta_t2[2], *beta_out[BETA_OUTPUTS];
    // gamma
    lpass gamma_pass[GAMMA_STAGES];
    struct lsfg_gamma_level {
        limg *t1[3], *t2[2], *out;
        struct {
            VkDescriptorSet first[HIST], sets[GAMMA_STAGES - 1];
        } g[LSFG_GENERATION_SLOTS];
    } gamma[MIPS];
    // delta
    lpass delta_pass[DELTA_STAGES];
    struct lsfg_delta_level {
        limg *t1[3], *t2[2], *out1, *out2;
        struct {
            VkDescriptorSet first[HIST], sixth[HIST], sets[DELTA_STAGES - 2];
        } g[LSFG_GENERATION_SLOTS];
    } delta[DELTA_N];
    // generate
    lpass gen_pass;
    VkDescriptorSet gen_sets[LSFG_GENERATION_SLOTS][LSFG_MAX_GENERATIONS][2];
    VkExtent2D out_ext;
};

static void llog(const lsfg_vk_ctx* ctx, int is_err, const char* fmt, ...) {
    if (!ctx || !ctx->log_msg) {
        return;
    }
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    ctx->log_msg(is_err, buf, ctx->user);
}

static int load_vk_fns(const lsfg_vk_ctx* ctx, lsfg_vk_fns* out) {
    memset(out, 0, sizeof(*out));
    if (!ctx || !ctx->device || !ctx->get_device_proc_addr) {
        return 0;
    }
#define LOAD_FN(f)                                                                                 \
    out->f = (PFN_##f)ctx->get_device_proc_addr(ctx->device, #f);                                  \
    if (!out->f) {                                                                                 \
        llog(ctx, 1, "lsfg: missing Vulkan device proc %s", #f);                                   \
        return 0;                                                                                  \
    }
    LSFG_VK_FNS(LOAD_FN)
#undef LOAD_FN
    return 1;
}

static uint32_t find_mem_type(const VkPhysicalDeviceMemoryProperties* props, uint32_t bits,
                              VkMemoryPropertyFlags want) {
    for (uint32_t i = 0; i < props->memoryTypeCount; i++) {
        if ((bits & (1u << i)) && (props->memoryTypes[i].propertyFlags & want) == want) {
            return i;
        }
    }
    return UINT32_MAX;
}

static size_t gen_slot(size_t count, size_t gen) {
    return (count - 1) * count / 2 + gen;
}

static float slot_timestamp(size_t slot) {
    size_t count = 1;
    while (gen_slot(count + 1, 0) <= slot) {
        count++;
    }
    return (float)(slot - gen_slot(count, 0) + 1) / (float)(count + 1);
}

static uint32_t groups(uint32_t size, uint32_t shift) {
    return (size + (1u << shift) - 1u) >> shift;
}

static limg* img_new(lsfg_chain* c, VkExtent2D ext, VkFormat fmt) {
    if (c->bad) {
        return NULL;
    }
    if (c->nimg >= MAX_IMAGES) {
        llog(&c->ctx, 1, "lsfg: more than %d images", MAX_IMAGES);
        c->bad = 1;
        return NULL;
    }
    limg* im = &c->imgs[c->nimg++];
    im->ext.width = ext.width ? ext.width : 1u;
    im->ext.height = ext.height ? ext.height : 1u;
    im->fmt = fmt;
    VkImageCreateInfo ci = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = fmt,
        .extent = {im->ext.width, im->ext.height, 1},
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                 VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    VkResult r = c->vk.vkCreateImage(c->ctx.device, &ci, NULL, &im->img);
    VkMemoryRequirements mr = {0};
    if (!r) {
        c->vk.vkGetImageMemoryRequirements(c->ctx.device, im->img, &mr);
    }
    uint32_t mt = find_mem_type(&c->ctx.mem_props, mr.memoryTypeBits,
                                VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (!r && mt == UINT32_MAX) {
        r = VK_ERROR_OUT_OF_DEVICE_MEMORY;
    }
    VkMemoryAllocateInfo ai = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = mr.size,
        .memoryTypeIndex = mt,
    };
    if (!r) {
        r = c->vk.vkAllocateMemory(c->ctx.device, &ai, NULL, &im->mem);
    }
    if (!r) {
        r = c->vk.vkBindImageMemory(c->ctx.device, im->img, im->mem, 0);
    }
    VkImageViewCreateInfo vi = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = im->img,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = fmt,
        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
    };
    if (!r) {
        r = c->vk.vkCreateImageView(c->ctx.device, &vi, NULL, &im->view);
    }
    if (r) {
        llog(&c->ctx, 1, "lsfg: image %ux%u format %d failed: %d", im->ext.width, im->ext.height,
             (int)fmt, (int)r);
        c->bad = 1;
        return NULL;
    }
    return im;
}

static VkSampler sampler_new(lsfg_chain* c, VkSamplerAddressMode mode, VkCompareOp op, int white) {
    VkSamplerCreateInfo si = {
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_LINEAR,
        .minFilter = VK_FILTER_LINEAR,
        .mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR,
        .addressModeU = mode,
        .addressModeV = mode,
        .addressModeW = mode,
        .compareOp = op,
        .maxLod = VK_LOD_CLAMP_NONE,
        .borderColor =
            white ? VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE : VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK,
    };
    VkSampler s = VK_NULL_HANDLE;
    if (c->vk.vkCreateSampler(c->ctx.device, &si, NULL, &s) != VK_SUCCESS) {
        llog(&c->ctx, 1, "lsfg: sampler create failed");
        c->bad = 1;
    }
    return s;
}

typedef struct {
    uint32_t input_offset[2];
    uint32_t first_iter;
    uint32_t first_iter_s;
    uint32_t advanced_color_kind;
    uint32_t hdr_support;
    float resolution_inv_scale;
    float timestamp;
    float ui_threshold;
    uint32_t pad[3];
} lconst;

typedef char lconst_size_check[(sizeof(lconst) == 48) ? 1 : -1];

static VkDeviceSize ubo_get(lsfg_chain* c, float flow_scale, float ts, int fi, int fis) {
    for (int i = 0; i < c->nubo; i++) {
        if (c->ubo[i].key.ts == ts && c->ubo[i].key.fi == fi && c->ubo[i].key.fis == fis) {
            return c->ubo[i].off;
        }
    }
    if (c->nubo >= MAX_UBO) {
        llog(&c->ctx, 1, "lsfg: more than %d constant blocks", MAX_UBO);
        c->bad = 1;
        return 0;
    }
    lubo* u = &c->ubo[c->nubo];
    u->key.ts = ts;
    u->key.fi = fi;
    u->key.fis = fis;
    u->off = (VkDeviceSize)c->nubo * c->ustride;
    c->nubo++;
    lconst k = {{0, 0}, fi ? 1u : 0u, fis ? 1u : 0u, 0, 0, 1.0f / flow_scale, ts, 0.5f, {0, 0, 0}};
    if (c->umap) {
        memcpy(c->umap + u->off, &k, sizeof(k));
    }
    return u->off;
}

typedef struct {
    int n;
    VkDescriptorType t;
} lbind;

static void pass_new(lsfg_chain* c, lpass* p, const lsfg_modules* mods, uint32_t id, const lbind* b,
                     int nb) {
    if (c->bad) {
        return;
    }
    VkDescriptorSetLayoutBinding bs[32];
    uint32_t n = 0;
    for (int i = 0; i < nb; i++) {
        for (int j = 0; j < b[i].n && n < 32; j++, n++) {
            bs[n].binding = n;
            bs[n].descriptorType = b[i].t;
            bs[n].descriptorCount = 1;
            bs[n].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
            bs[n].pImmutableSamplers = NULL;
        }
    }
    VkDescriptorSetLayoutCreateInfo dl = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = n,
        .pBindings = bs,
    };
    VkResult r = c->vk.vkCreateDescriptorSetLayout(c->ctx.device, &dl, NULL, &p->dsl);
    VkPipelineLayoutCreateInfo li = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1,
        .pSetLayouts = &p->dsl,
    };
    if (!r) {
        r = c->vk.vkCreatePipelineLayout(c->ctx.device, &li, NULL, &p->pl);
    }
    const lsfg_module* m = lsfg_module_get(mods, id);
    VkShaderModule sm = VK_NULL_HANDLE;
    VkShaderModuleCreateInfo mi = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = m ? m->nwords * 4u : 0u,
        .pCode = m ? m->words : NULL,
    };
    if (!r) {
        r = m ? c->vk.vkCreateShaderModule(c->ctx.device, &mi, NULL, &sm)
              : VK_ERROR_INITIALIZATION_FAILED;
    }
    VkComputePipelineCreateInfo pi = {
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage =
            {
                .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                .module = sm,
                .pName = "main",
            },
        .layout = p->pl,
    };
    if (!r) {
        r = c->vk.vkCreateComputePipelines(c->ctx.device, VK_NULL_HANDLE, 1, &pi, NULL, &p->pipe);
    }
    if (sm) {
        c->vk.vkDestroyShaderModule(c->ctx.device, sm, NULL);
    }
    if (r) {
        llog(&c->ctx, 1, "lsfg: pipeline of shader %u failed: %d", id, (int)r);
        c->bad = 1;
    }
}

static VkDescriptorSet set_new(lsfg_chain* c, const lpass* p) {
    if (c->bad) {
        return VK_NULL_HANDLE;
    }
    VkDescriptorSet s = VK_NULL_HANDLE;
    VkDescriptorSetAllocateInfo ai = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = c->pool,
        .descriptorSetCount = 1,
        .pSetLayouts = &p->dsl,
    };
    VkResult r = c->vk.vkAllocateDescriptorSets(c->ctx.device, &ai, &s);
    if (r) {
        llog(&c->ctx, 1, "lsfg: descriptor set alloc failed: %d", (int)r);
        c->bad = 1;
    }
    return s;
}

typedef struct {
    lsfg_chain* c;
    VkDescriptorSet set;
    uint32_t n;
    VkWriteDescriptorSet w[32];
    VkDescriptorImageInfo ii[32];
    VkDescriptorBufferInfo bi[32];
} lwriter;

static void w_begin(lwriter* w, lsfg_chain* c, VkDescriptorSet s) {
    w->c = c;
    w->set = s;
    w->n = 0;
}

static void w_image(lwriter* w, VkDescriptorType t, VkSampler s, VkImageView v) {
    if (w->n >= 32) {
        return;
    }
    w->ii[w->n].sampler = s;
    w->ii[w->n].imageView = v;
    w->ii[w->n].imageLayout = v ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_UNDEFINED;
    memset(&w->w[w->n], 0, sizeof(w->w[w->n]));
    w->w[w->n].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w->w[w->n].dstSet = w->set;
    w->w[w->n].dstBinding = w->n;
    w->w[w->n].descriptorCount = 1;
    w->w[w->n].descriptorType = t;
    w->w[w->n].pImageInfo = &w->ii[w->n];
    w->n++;
}

static void w_samp(lwriter* w, VkSampler s) {
    w_image(w, VK_DESCRIPTOR_TYPE_SAMPLER, s, VK_NULL_HANDLE);
}
static void w_tex(lwriter* w, const limg* im) {
    w_image(w, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_NULL_HANDLE, im ? im->view : VK_NULL_HANDLE);
}
static void w_texs(lwriter* w, limg* const* ims, int n) {
    for (int i = 0; i < n; i++) {
        w_tex(w, ims[i]);
    }
}
static void w_store(lwriter* w, const limg* im) {
    w_image(w, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_NULL_HANDLE, im ? im->view : VK_NULL_HANDLE);
}
static void w_stores(lwriter* w, limg* const* ims, int n) {
    for (int i = 0; i < n; i++) {
        w_store(w, ims[i]);
    }
}
static void w_view(lwriter* w, VkImageView v) {
    w_image(w, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_NULL_HANDLE, v);
}
static void w_ubo(lwriter* w, VkDeviceSize off) {
    if (w->n >= 32) {
        return;
    }
    w->bi[w->n].buffer = w->c->ubuf;
    w->bi[w->n].offset = off;
    w->bi[w->n].range = sizeof(lconst);
    memset(&w->w[w->n], 0, sizeof(w->w[w->n]));
    w->w[w->n].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w->w[w->n].dstSet = w->set;
    w->w[w->n].dstBinding = w->n;
    w->w[w->n].descriptorCount = 1;
    w->w[w->n].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    w->w[w->n].pBufferInfo = &w->bi[w->n];
    w->n++;
}
static void w_end(lwriter* w) {
    if (!w->c->bad && w->n) {
        w->c->vk.vkUpdateDescriptorSets(w->c->ctx.device, w->n, w->w, 0, NULL);
    }
}

static void barrier(const lsfg_chain* c, VkCommandBuffer cb, VkPipelineStageFlags src,
                    VkAccessFlags sa, VkPipelineStageFlags dst, VkAccessFlags da) {
    VkMemoryBarrier mb = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask = sa,
        .dstAccessMask = da,
    };
    c->vk.vkCmdPipelineBarrier(cb, src, dst, 0, 1, &mb, 0, NULL, 0, NULL);
}

static void cbar(const lsfg_chain* c, VkCommandBuffer cb) {
    barrier(c, cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
}

static void run(const lsfg_chain* c, VkCommandBuffer cb, const lpass* p, VkDescriptorSet s,
                uint32_t gx, uint32_t gy) {
    c->vk.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, p->pipe);
    c->vk.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, p->pl, 0, 1, &s, 0, NULL);
    c->vk.vkCmdDispatch(cb, gx, gy, 1);
}

#define S_UBO VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
#define S_SMP VK_DESCRIPTOR_TYPE_SAMPLER
#define S_TEX VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE
#define S_STO VK_DESCRIPTOR_TYPE_STORAGE_IMAGE
#define PASS(p, id, ...)                                                                           \
    do {                                                                                           \
        const lbind b_[] = {__VA_ARGS__};                                                          \
        pass_new(c, p, mods, id, b_, (int)(sizeof(b_) / sizeof(b_[0])));                           \
    } while (0)

static VkExtent2D halve(VkExtent2D e) {
    VkExtent2D out = {(e.width + 1u) >> 1, (e.height + 1u) >> 1};
    return out;
}

lsfg_chain* lsfg_chain_new(const lsfg_vk_ctx* ctx, const lsfg_modules* mods, VkExtent2D ext,
                           float flow_scale, VkImageView out_views[LSFG_MAX_GENERATIONS]) {
    lsfg_chain* c = (lsfg_chain*)calloc(1, sizeof(*c));
    if (!c) {
        return NULL;
    }
    c->ctx = *ctx;
    if (!load_vk_fns(&c->ctx, &c->vk)) {
        free(c);
        return NULL;
    }
    lwriter w;

    VkDescriptorPoolSize ps[4] = {
        {S_UBO, DESCRIPTORS_PER_TYPE},
        {S_SMP, DESCRIPTORS_PER_TYPE},
        {S_TEX, DESCRIPTORS_PER_TYPE},
        {S_STO, DESCRIPTORS_PER_TYPE},
    };
    VkDescriptorPoolCreateInfo pi = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = FIXED_SETS + SETS_PER_SLOT * LSFG_GENERATION_SLOTS,
        .poolSizeCount = 4,
        .pPoolSizes = ps,
    };
    if (c->vk.vkCreateDescriptorPool(c->ctx.device, &pi, NULL, &c->pool) != VK_SUCCESS) {
        llog(&c->ctx, 1, "lsfg: descriptor pool create failed");
        c->bad = 1;
    }
    c->samp = sampler_new(c, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER, VK_COMPARE_OP_NEVER, 0);
    c->samp_border =
        sampler_new(c, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER, VK_COMPARE_OP_NEVER, 1);
    c->samp_edge = sampler_new(c, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_COMPARE_OP_ALWAYS, 0);

    VkDeviceSize al = c->ctx.ubo_align ? c->ctx.ubo_align : 256u;
    c->ustride = (sizeof(lconst) + al - 1u) / al * al;
    VkBufferCreateInfo bi = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = c->ustride * MAX_UBO,
        .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    VkResult r = c->vk.vkCreateBuffer(c->ctx.device, &bi, NULL, &c->ubuf);
    VkMemoryRequirements mr = {0};
    if (!r) {
        c->vk.vkGetBufferMemoryRequirements(c->ctx.device, c->ubuf, &mr);
    }
    uint32_t umt =
        find_mem_type(&c->ctx.mem_props, mr.memoryTypeBits,
                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (!r && umt == UINT32_MAX) {
        r = VK_ERROR_OUT_OF_DEVICE_MEMORY;
    }
    VkMemoryAllocateInfo uai = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = mr.size,
        .memoryTypeIndex = umt,
    };
    if (!r) {
        r = c->vk.vkAllocateMemory(c->ctx.device, &uai, NULL, &c->umem);
    }
    if (!r) {
        r = c->vk.vkBindBufferMemory(c->ctx.device, c->ubuf, c->umem, 0);
    }
    void* map = NULL;
    if (!r) {
        r = c->vk.vkMapMemory(c->ctx.device, c->umem, 0, VK_WHOLE_SIZE, 0, &map);
    }
    if (r) {
        llog(&c->ctx, 1, "lsfg: uniform buffer failed: %d", (int)r);
        c->bad = 1;
    } else {
        c->umap = (uint8_t*)map;
    }

    // Inputs
    for (int i = 0; i < 2; i++) {
        c->frames[i] = img_new(c, ext, LSFG_FORMAT);
    }

    // Mipmaps
    PASS(&c->mip_pass, LSFG_SH_MIPMAPS, {1, S_UBO}, {1, S_SMP}, {1, S_TEX}, {MIPS, S_STO});
    c->flow_ext.width = (uint32_t)(ext.width * flow_scale);
    c->flow_ext.height = (uint32_t)(ext.height * flow_scale);
    if (!c->flow_ext.width) {
        c->flow_ext.width = 1;
    }
    if (!c->flow_ext.height) {
        c->flow_ext.height = 1;
    }
    for (int i = 0; i < MIPS; i++) {
        VkExtent2D me = {c->flow_ext.width >> i, c->flow_ext.height >> i};
        c->mip[i] = img_new(c, me, LSFG_FLOW_FORMAT);
    }
    for (int i = 0; i < 2; i++) {
        c->mip_sets[i] = set_new(c, &c->mip_pass);
        w_begin(&w, c, c->mip_sets[i]);
        w_ubo(&w, ubo_get(c, flow_scale, 0.0f, 0, 0));
        w_samp(&w, c->samp);
        w_tex(&w, c->frames[i]);
        w_stores(&w, c->mip, MIPS);
        w_end(&w);
    }

    // Alpha
    PASS(&c->alpha_pass[0], 290, {1, S_SMP}, {1, S_TEX}, {1, S_STO});
    PASS(&c->alpha_pass[1], 291, {1, S_SMP}, {1, S_TEX}, {1, S_STO});
    PASS(&c->alpha_pass[2], 292, {1, S_SMP}, {1, S_TEX}, {2, S_STO});
    PASS(&c->alpha_pass[3], 293, {1, S_SMP}, {2, S_TEX}, {2, S_STO});
    for (int l = 0; l < MIPS && !c->bad; l++) {
        struct lsfg_alpha_level* a = &c->alpha[l];
        a->input = c->mip[l];
        VkExtent2D half = halve(a->input->ext);
        VkExtent2D quarter = halve(half);
        a->t1 = img_new(c, half, LSFG_FORMAT);
        a->t2 = img_new(c, half, LSFG_FORMAT);
        for (int i = 0; i < 2; i++) {
            a->t3[i] = img_new(c, quarter, LSFG_FORMAT);
            for (int j = 0; j < HIST; j++) {
                a->out[j][i] = img_new(c, quarter, LSFG_FORMAT);
            }
        }
        for (int s = 0; s < ALPHA_STAGES - 1; s++) {
            a->sets[s] = set_new(c, &c->alpha_pass[s]);
        }
        for (int h = 0; h < HIST; h++) {
            a->last[h] = set_new(c, &c->alpha_pass[3]);
        }
        if (c->bad) {
            break;
        }
        w_begin(&w, c, a->sets[0]);
        w_samp(&w, c->samp);
        w_tex(&w, a->input);
        w_store(&w, a->t1);
        w_end(&w);
        w_begin(&w, c, a->sets[1]);
        w_samp(&w, c->samp);
        w_tex(&w, a->t1);
        w_store(&w, a->t2);
        w_end(&w);
        w_begin(&w, c, a->sets[2]);
        w_samp(&w, c->samp);
        w_tex(&w, a->t2);
        w_stores(&w, a->t3, 2);
        w_end(&w);
        for (int h = 0; h < HIST; h++) {
            w_begin(&w, c, a->last[h]);
            w_samp(&w, c->samp);
            w_texs(&w, a->t3, 2);
            w_stores(&w, a->out[h], 2);
            w_end(&w);
        }
    }

    // Beta
    PASS(&c->beta_pass[0], 298, {1, S_SMP}, {6, S_TEX}, {2, S_STO});
    for (int i = 1; i < BETA_STAGES - 1; i++) {
        PASS(&c->beta_pass[i], 298u + (uint32_t)i, {1, S_SMP}, {2, S_TEX}, {2, S_STO});
    }
    PASS(&c->beta_pass[4], 302, {1, S_UBO}, {1, S_SMP}, {2, S_TEX}, {6, S_STO});
    if (!c->bad) {
        limg* (*in)[2] = c->alpha[0].out;
        VkExtent2D e = in[0][0]->ext;
        for (int i = 0; i < 2; i++) {
            c->beta_t1[i] = img_new(c, e, LSFG_FORMAT);
            c->beta_t2[i] = img_new(c, e, LSFG_FORMAT);
        }
        for (int i = 0; i < BETA_OUTPUTS; i++) {
            VkExtent2D be = {e.width >> i, e.height >> i};
            c->beta_out[i] = img_new(c, be, LSFG_FLOW_FORMAT);
        }
        for (int h = 0; h < HIST; h++) {
            c->beta_first[h] = set_new(c, &c->beta_pass[0]);
        }
        for (int s = 0; s < BETA_STAGES - 1; s++) {
            c->beta_sets[s] = set_new(c, &c->beta_pass[s + 1]);
        }
        for (int h = 0; h < HIST && !c->bad; h++) {
            w_begin(&w, c, c->beta_first[h]);
            w_samp(&w, c->samp_border);
            w_texs(&w, in[(h + 1) % HIST], 2);
            w_texs(&w, in[(h + 2) % HIST], 2);
            w_texs(&w, in[h % HIST], 2);
            w_stores(&w, c->beta_t1, 2);
            w_end(&w);
        }
        if (!c->bad) {
            w_begin(&w, c, c->beta_sets[0]);
            w_samp(&w, c->samp);
            w_texs(&w, c->beta_t1, 2);
            w_stores(&w, c->beta_t2, 2);
            w_end(&w);
            w_begin(&w, c, c->beta_sets[1]);
            w_samp(&w, c->samp);
            w_texs(&w, c->beta_t2, 2);
            w_stores(&w, c->beta_t1, 2);
            w_end(&w);
            w_begin(&w, c, c->beta_sets[2]);
            w_samp(&w, c->samp);
            w_texs(&w, c->beta_t1, 2);
            w_stores(&w, c->beta_t2, 2);
            w_end(&w);
            w_begin(&w, c, c->beta_sets[3]);
            w_ubo(&w, ubo_get(c, flow_scale, 0.5f, 0, 0));
            w_samp(&w, c->samp);
            w_texs(&w, c->beta_t2, 2);
            w_stores(&w, c->beta_out, BETA_OUTPUTS);
            w_end(&w);
        }
    }

    // Gamma and delta
    PASS(&c->gamma_pass[0], 280, {1, S_UBO}, {2, S_SMP}, {5, S_TEX}, {3, S_STO});
    PASS(&c->gamma_pass[1], 282, {1, S_SMP}, {3, S_TEX}, {2, S_STO});
    PASS(&c->gamma_pass[2], 283, {1, S_SMP}, {2, S_TEX}, {2, S_STO});
    PASS(&c->gamma_pass[3], 284, {1, S_SMP}, {2, S_TEX}, {2, S_STO});
    PASS(&c->gamma_pass[4], 285, {1, S_UBO}, {2, S_SMP}, {4, S_TEX}, {1, S_STO});
    PASS(&c->delta_pass[0], 280, {1, S_UBO}, {2, S_SMP}, {5, S_TEX}, {3, S_STO});
    PASS(&c->delta_pass[1], 286, {1, S_SMP}, {3, S_TEX}, {2, S_STO});
    PASS(&c->delta_pass[2], 287, {1, S_SMP}, {2, S_TEX}, {2, S_STO});
    PASS(&c->delta_pass[3], 288, {1, S_SMP}, {2, S_TEX}, {2, S_STO});
    PASS(&c->delta_pass[4], 289, {1, S_UBO}, {2, S_SMP}, {4, S_TEX}, {1, S_STO});
    PASS(&c->delta_pass[5], 281, {1, S_UBO}, {2, S_SMP}, {6, S_TEX}, {1, S_STO});
    for (int i = 6; i < DELTA_STAGES - 1; i++) {
        PASS(&c->delta_pass[i], 294u + (uint32_t)(i - 6), {1, S_SMP}, {1, S_TEX}, {1, S_STO});
    }
    PASS(&c->delta_pass[9], 297, {1, S_UBO}, {2, S_SMP}, {2, S_TEX}, {1, S_STO});

    for (int i = 0; i < MIPS && !c->bad; i++) {
        int level = MIPS - 1 - i;
        limg* (*in)[2] = c->alpha[level].out;
        limg* flow = c->beta_out[level < BETA_OUTPUTS - 1 ? level : BETA_OUTPUTS - 1];
        limg* prev = i == 0 ? NULL : c->gamma[i - 1].out;
        struct lsfg_gamma_level* g = &c->gamma[i];
        VkExtent2D e = in[0][0]->ext;
        for (int k = 0; k < 3; k++) {
            g->t1[k] = img_new(c, e, LSFG_FORMAT);
        }
        for (int k = 0; k < 2; k++) {
            g->t2[k] = img_new(c, e, LSFG_FORMAT);
        }
        g->out = img_new(c, e, LSFG_MOTION_FORMAT);
        for (int s = 0; s < LSFG_GENERATION_SLOTS && !c->bad; s++) {
            VkDeviceSize ub = ubo_get(c, flow_scale, slot_timestamp((size_t)s), prev == NULL, 0);
            for (int h = 0; h < HIST; h++) {
                g->g[s].first[h] = set_new(c, &c->gamma_pass[0]);
            }
            for (int k = 0; k < GAMMA_STAGES - 1; k++) {
                g->g[s].sets[k] = set_new(c, &c->gamma_pass[k + 1]);
            }
            if (c->bad) {
                break;
            }
            for (int h = 0; h < HIST; h++) {
                w_begin(&w, c, g->g[s].first[h]);
                w_ubo(&w, ub);
                w_samp(&w, c->samp_border);
                w_samp(&w, c->samp_edge);
                w_texs(&w, in[(h + 2) % HIST], 2);
                w_texs(&w, in[h % HIST], 2);
                w_tex(&w, prev);
                w_stores(&w, g->t1, 3);
                w_end(&w);
            }
            w_begin(&w, c, g->g[s].sets[0]);
            w_samp(&w, c->samp);
            w_texs(&w, g->t1, 3);
            w_stores(&w, g->t2, 2);
            w_end(&w);
            w_begin(&w, c, g->g[s].sets[1]);
            w_samp(&w, c->samp);
            w_texs(&w, g->t2, 2);
            w_store(&w, g->t1[0]);
            w_store(&w, g->t1[1]);
            w_end(&w);
            w_begin(&w, c, g->g[s].sets[2]);
            w_samp(&w, c->samp);
            w_tex(&w, g->t1[0]);
            w_tex(&w, g->t1[1]);
            w_stores(&w, g->t2, 2);
            w_end(&w);
            w_begin(&w, c, g->g[s].sets[3]);
            w_ubo(&w, ub);
            w_samp(&w, c->samp);
            w_samp(&w, c->samp_edge);
            w_texs(&w, g->t2, 2);
            w_tex(&w, prev);
            w_tex(&w, flow);
            w_store(&w, g->out);
            w_end(&w);
        }
        if (i < FIRST_DELTA_LEVEL || c->bad) {
            continue;
        }
        int di = i - FIRST_DELTA_LEVEL;
        struct lsfg_delta_level* d = &c->delta[di];
        limg* pg = i == FIRST_DELTA_LEVEL ? NULL : c->gamma[i - 1].out;
        limg* p1 = i == FIRST_DELTA_LEVEL ? NULL : c->delta[di - 1].out1;
        limg* p2 = i == FIRST_DELTA_LEVEL ? NULL : c->delta[di - 1].out2;
        limg* dflow = c->beta_out[level];
        for (int k = 0; k < 3; k++) {
            d->t1[k] = img_new(c, e, LSFG_FORMAT);
        }
        for (int k = 0; k < 2; k++) {
            d->t2[k] = img_new(c, e, LSFG_FORMAT);
        }
        d->out1 = img_new(c, e, LSFG_MOTION_FORMAT);
        d->out2 = img_new(c, e, LSFG_MOTION_FORMAT);
        for (int s = 0; s < LSFG_GENERATION_SLOTS && !c->bad; s++) {
            VkDeviceSize ub = ubo_get(c, flow_scale, slot_timestamp((size_t)s), 0, pg == NULL);
            for (int h = 0; h < HIST; h++) {
                d->g[s].first[h] = set_new(c, &c->delta_pass[0]);
                d->g[s].sixth[h] = set_new(c, &c->delta_pass[5]);
            }
            for (int k = 0; k < 4; k++) {
                d->g[s].sets[k] = set_new(c, &c->delta_pass[k + 1]);
            }
            for (int k = 4; k < DELTA_STAGES - 2; k++) {
                d->g[s].sets[k] = set_new(c, &c->delta_pass[k + 2]);
            }
            if (c->bad) {
                break;
            }
            for (int h = 0; h < HIST; h++) {
                w_begin(&w, c, d->g[s].first[h]);
                w_ubo(&w, ub);
                w_samp(&w, c->samp_border);
                w_samp(&w, c->samp_edge);
                w_texs(&w, in[(h + 2) % HIST], 2);
                w_texs(&w, in[h % HIST], 2);
                w_tex(&w, pg);
                w_stores(&w, d->t1, 3);
                w_end(&w);
                w_begin(&w, c, d->g[s].sixth[h]);
                w_ubo(&w, ub);
                w_samp(&w, c->samp_border);
                w_samp(&w, c->samp_edge);
                w_texs(&w, in[(h + 2) % HIST], 2);
                w_texs(&w, in[h % HIST], 2);
                w_tex(&w, pg);
                w_tex(&w, p1);
                w_store(&w, d->t2[0]);
                w_end(&w);
            }
            w_begin(&w, c, d->g[s].sets[0]);
            w_samp(&w, c->samp);
            w_texs(&w, d->t1, 3);
            w_stores(&w, d->t2, 2);
            w_end(&w);
            w_begin(&w, c, d->g[s].sets[1]);
            w_samp(&w, c->samp);
            w_texs(&w, d->t2, 2);
            w_store(&w, d->t1[0]);
            w_store(&w, d->t1[1]);
            w_end(&w);
            w_begin(&w, c, d->g[s].sets[2]);
            w_samp(&w, c->samp);
            w_tex(&w, d->t1[0]);
            w_tex(&w, d->t1[1]);
            w_stores(&w, d->t2, 2);
            w_end(&w);
            w_begin(&w, c, d->g[s].sets[3]);
            w_ubo(&w, ub);
            w_samp(&w, c->samp);
            w_samp(&w, c->samp_edge);
            w_texs(&w, d->t2, 2);
            w_tex(&w, pg);
            w_tex(&w, dflow);
            w_store(&w, d->out1);
            w_end(&w);
            w_begin(&w, c, d->g[s].sets[4]);
            w_samp(&w, c->samp);
            w_tex(&w, d->t2[0]);
            w_store(&w, d->t1[0]);
            w_end(&w);
            w_begin(&w, c, d->g[s].sets[5]);
            w_samp(&w, c->samp);
            w_tex(&w, d->t1[0]);
            w_store(&w, d->t2[0]);
            w_end(&w);
            w_begin(&w, c, d->g[s].sets[6]);
            w_samp(&w, c->samp);
            w_tex(&w, d->t2[0]);
            w_store(&w, d->t1[0]);
            w_end(&w);
            w_begin(&w, c, d->g[s].sets[7]);
            w_ubo(&w, ub);
            w_samp(&w, c->samp);
            w_samp(&w, c->samp_edge);
            w_tex(&w, d->t1[0]);
            w_tex(&w, p2);
            w_store(&w, d->out2);
            w_end(&w);
        }
    }

    // Generate
    PASS(&c->gen_pass, LSFG_SH_GENERATE, {1, S_UBO}, {2, S_SMP}, {5, S_TEX}, {1, S_STO});
    c->out_ext = ext;
    for (int s = 0; s < LSFG_GENERATION_SLOTS && !c->bad; s++) {
        VkDeviceSize ub = ubo_get(c, flow_scale, slot_timestamp((size_t)s), 0, 0);
        for (int t = 0; t < LSFG_MAX_GENERATIONS; t++) {
            for (int k = 0; k < 2 && !c->bad; k++) {
                c->gen_sets[s][t][k] = set_new(c, &c->gen_pass);
                if (c->bad) {
                    break;
                }
                w_begin(&w, c, c->gen_sets[s][t][k]);
                w_ubo(&w, ub);
                w_samp(&w, c->samp);
                w_samp(&w, c->samp_edge);
                w_tex(&w, c->frames[1 - k]);
                w_tex(&w, c->frames[k]);
                w_tex(&w, c->gamma[MIPS - 1].out);
                w_tex(&w, c->delta[DELTA_N - 1].out1);
                w_tex(&w, c->delta[DELTA_N - 1].out2);
                w_view(&w, out_views[t]);
                w_end(&w);
            }
        }
    }

    // Transition all internal chain images to GENERAL once.
    if (!c->bad) {
        VkCommandPoolCreateInfo cpi = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
            .queueFamilyIndex = c->ctx.queue_family,
        };
        VkCommandBuffer cb = VK_NULL_HANDLE;
        VkFence fence = VK_NULL_HANDLE;
        r = c->vk.vkCreateCommandPool(c->ctx.device, &cpi, NULL, &c->cpool);
        VkCommandBufferAllocateInfo cai = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
            .commandPool = c->cpool,
            .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
            .commandBufferCount = 1,
        };
        if (!r) {
            r = c->vk.vkAllocateCommandBuffers(c->ctx.device, &cai, &cb);
        }
        VkFenceCreateInfo fci = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        if (!r) {
            r = c->vk.vkCreateFence(c->ctx.device, &fci, NULL, &fence);
        }
        VkCommandBufferBeginInfo cbi = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
            .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
        };
        if (!r) {
            r = c->vk.vkBeginCommandBuffer(cb, &cbi);
        }
        if (!r) {
            VkImageMemoryBarrier bars[MAX_IMAGES];
            for (int i = 0; i < c->nimg; i++) {
                memset(&bars[i], 0, sizeof(bars[i]));
                bars[i].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
                bars[i].dstAccessMask =
                    VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT |
                    VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
                bars[i].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
                bars[i].newLayout = VK_IMAGE_LAYOUT_GENERAL;
                bars[i].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                bars[i].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                bars[i].image = c->imgs[i].img;
                bars[i].subresourceRange = (VkImageSubresourceRange){VK_IMAGE_ASPECT_COLOR_BIT, 0,
                                                                     1, 0, 1};
            }
            c->vk.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                       VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL,
                                       (uint32_t)c->nimg, bars);
            r = c->vk.vkEndCommandBuffer(cb);
        }
        VkSubmitInfo si = {
            .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
            .commandBufferCount = 1,
            .pCommandBuffers = &cb,
        };
        if (!r) {
            if (c->ctx.queue_submit) {
                r = c->ctx.queue_submit(c->ctx.queue, &si, fence, c->ctx.user);
            } else {
                r = c->vk.vkQueueSubmit(c->ctx.queue, 1, &si, fence);
            }
            if (!r) {
                r = c->vk.vkWaitForFences(c->ctx.device, 1, &fence, VK_TRUE, 5000000000ULL);
            }
        }
        if (fence) {
            c->vk.vkDestroyFence(c->ctx.device, fence, NULL);
        }
        if (r) {
            llog(&c->ctx, 1, "lsfg: layout setup failed: %d", (int)r);
            c->bad = 1;
        }
    }
    if (c->bad) {
        lsfg_chain_free(c);
        return NULL;
    }
    llog(&c->ctx, 0, "lsfg: chain %ux%u, flow %ux%u (scale %.2f): %d images, %d constant blocks",
         ext.width, ext.height, c->flow_ext.width, c->flow_ext.height, (double)flow_scale, c->nimg,
         c->nubo);
    return c;
}

static void pass_free(const lsfg_chain* c, lpass* p) {
    if (p->pipe) {
        c->vk.vkDestroyPipeline(c->ctx.device, p->pipe, NULL);
    }
    if (p->pl) {
        c->vk.vkDestroyPipelineLayout(c->ctx.device, p->pl, NULL);
    }
    if (p->dsl) {
        c->vk.vkDestroyDescriptorSetLayout(c->ctx.device, p->dsl, NULL);
    }
}

void lsfg_chain_free(lsfg_chain* c) {
    if (!c) {
        return;
    }
    for (int i = 0; i < c->nimg; i++) {
        if (c->imgs[i].view) {
            c->vk.vkDestroyImageView(c->ctx.device, c->imgs[i].view, NULL);
        }
        if (c->imgs[i].img) {
            c->vk.vkDestroyImage(c->ctx.device, c->imgs[i].img, NULL);
        }
        if (c->imgs[i].mem) {
            c->vk.vkFreeMemory(c->ctx.device, c->imgs[i].mem, NULL);
        }
    }
    pass_free(c, &c->mip_pass);
    pass_free(c, &c->gen_pass);
    for (int i = 0; i < ALPHA_STAGES; i++) {
        pass_free(c, &c->alpha_pass[i]);
    }
    for (int i = 0; i < BETA_STAGES; i++) {
        pass_free(c, &c->beta_pass[i]);
    }
    for (int i = 0; i < GAMMA_STAGES; i++) {
        pass_free(c, &c->gamma_pass[i]);
    }
    for (int i = 0; i < DELTA_STAGES; i++) {
        pass_free(c, &c->delta_pass[i]);
    }
    if (c->pool) {
        c->vk.vkDestroyDescriptorPool(c->ctx.device, c->pool, NULL);
    }
    if (c->cpool) {
        c->vk.vkDestroyCommandPool(c->ctx.device, c->cpool, NULL);
    }
    if (c->samp) {
        c->vk.vkDestroySampler(c->ctx.device, c->samp, NULL);
    }
    if (c->samp_border) {
        c->vk.vkDestroySampler(c->ctx.device, c->samp_border, NULL);
    }
    if (c->samp_edge) {
        c->vk.vkDestroySampler(c->ctx.device, c->samp_edge, NULL);
    }
    if (c->ubuf) {
        c->vk.vkDestroyBuffer(c->ctx.device, c->ubuf, NULL);
    }
    if (c->umem) {
        c->vk.vkFreeMemory(c->ctx.device, c->umem, NULL);
    }
    free(c);
}

VkImage lsfg_chain_input(lsfg_chain* c, uint64_t count) {
    return c->frames[count % 2]->img;
}

void lsfg_chain_shared(lsfg_chain* c, VkCommandBuffer cb, uint64_t count) {
    barrier(c, cb, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    run(c, cb, &c->mip_pass, c->mip_sets[count % 2], groups(c->flow_ext.width, 6),
        groups(c->flow_ext.height, 6));
    for (int s = 0; s < ALPHA_STAGES; s++) {
        cbar(c, cb);
        c->vk.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, c->alpha_pass[s].pipe);
        for (int l = 0; l < MIPS; l++) {
            VkExtent2D e = s < 2 ? c->alpha[l].t1->ext : c->alpha[l].t3[0]->ext;
            VkDescriptorSet set =
                s < ALPHA_STAGES - 1 ? c->alpha[l].sets[s] : c->alpha[l].last[count % HIST];
            c->vk.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, c->alpha_pass[s].pl, 0,
                                          1, &set, 0, NULL);
            c->vk.vkCmdDispatch(cb, groups(e.width, 3), groups(e.height, 3), 1);
        }
    }
    VkExtent2D e = c->beta_t1[0]->ext;
    uint32_t gx = groups(e.width, 3);
    uint32_t gy = groups(e.height, 3);
    cbar(c, cb);
    run(c, cb, &c->beta_pass[0], c->beta_first[count % HIST], gx, gy);
    for (int s = 1; s < BETA_STAGES - 1; s++) {
        cbar(c, cb);
        run(c, cb, &c->beta_pass[s], c->beta_sets[s - 1], gx, gy);
    }
    cbar(c, cb);
    run(c, cb, &c->beta_pass[4], c->beta_sets[3], groups(e.width, 5), groups(e.height, 5));
}

void lsfg_chain_generate(lsfg_chain* c, VkCommandBuffer cb, uint64_t count, size_t ngen,
                         size_t gen) {
    size_t slot = gen_slot(ngen, gen);
    int h = (int)(count % HIST);
    for (int i = 0; i < MIPS; i++) {
        struct lsfg_gamma_level* g = &c->gamma[i];
        VkExtent2D e = g->t1[0]->ext;
        uint32_t gx = groups(e.width, 3);
        uint32_t gy = groups(e.height, 3);
        cbar(c, cb);
        run(c, cb, &c->gamma_pass[0], g->g[slot].first[h], gx, gy);
        for (int k = 1; k < GAMMA_STAGES; k++) {
            cbar(c, cb);
            run(c, cb, &c->gamma_pass[k], g->g[slot].sets[k - 1], gx, gy);
        }
        if (i < FIRST_DELTA_LEVEL) {
            continue;
        }
        struct lsfg_delta_level* d = &c->delta[i - FIRST_DELTA_LEVEL];
        cbar(c, cb);
        run(c, cb, &c->delta_pass[0], d->g[slot].first[h], gx, gy);
        for (int k = 1; k <= 4; k++) {
            cbar(c, cb);
            run(c, cb, &c->delta_pass[k], d->g[slot].sets[k - 1], gx, gy);
        }
        cbar(c, cb);
        run(c, cb, &c->delta_pass[5], d->g[slot].sixth[h], gx, gy);
        for (int k = 6; k < DELTA_STAGES; k++) {
            cbar(c, cb);
            run(c, cb, &c->delta_pass[k], d->g[slot].sets[k - 2], gx, gy);
        }
    }
    cbar(c, cb);
    run(c, cb, &c->gen_pass, c->gen_sets[slot][gen][count % 2], groups(c->out_ext.width, 4),
        groups(c->out_ext.height, 4));
}
