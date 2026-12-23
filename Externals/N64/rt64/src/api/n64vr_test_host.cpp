// A headset stand-in for the desktop test: fixed eyes, a few head poses, pictures to N64VR_OUT.
// Shots at N64VR_AT seconds; each is three display frames: head still, 10 cm to the right, 40 degrees
// to the left. N64VR_SCALE is the game's units per metre. SPDX-License-Identifier: GPL-3.0-or-later
#include "rt64_api_common.h"
#include "hle/rt64_vr.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>
#include "plume_vulkan.h"
using namespace RT64;
using Clock = std::chrono::steady_clock;
static constexpr uint32_t W = 1024, H = 1024;
struct Image {
    std::unique_ptr<RenderTexture> texture;
    std::unique_ptr<RenderFramebuffer> framebuffer;
    std::unique_ptr<RenderBuffer> buffer;
    bool pending = false;
};
class TestHost final : public VrHost {
    Image images[3]; // left, right, HUD
    std::vector<double> shots;
    size_t shot = 0;
    int pose = -1;
    bool hud = false, begun = false;
    float scale = 100.0f;
    std::string out;
    Clock::time_point start, next;
    VrWorkloadInfo info;
    uint64_t workloads = 0, eyeCalls = 0;
    void make() {
        RenderDevice *device = API.app->device.get();
        for (Image &i : images) {
            i.texture = device->createTexture(RenderTextureDesc::ColorTarget(W, H, RenderFormat::R8G8B8A8_UNORM));
            const RenderTexture *t = i.texture.get();
            i.framebuffer = device->createFramebuffer(RenderFramebufferDesc(&t, 1));
            i.buffer = device->createBuffer(RenderBufferDesc::ReadbackBuffer(uint64_t(W) * H * 4));
        }
        auto queue = device->createCommandQueue(RenderCommandListType::DIRECT);
        auto list = queue->createCommandList();
        auto fence = device->createCommandFence();
        list->begin();
        for (Image &i : images) list->barriers(RenderBarrierStage::GRAPHICS, RenderTextureBarrier(i.texture.get(), RenderTextureLayout::COLOR_WRITE));
        list->end();
        queue->executeCommandLists(list.get(), fence.get());
        queue->waitForCommandFence(fence.get());
    }
    void grab(RenderCommandList *list, Image &i) {
        list->barriers(RenderBarrierStage::COPY, RenderTextureBarrier(i.texture.get(), RenderTextureLayout::COPY_SOURCE));
        VkBufferImageCopy r = {};
        r.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        r.imageSubresource.layerCount = 1;
        r.imageExtent = { W, H, 1 };
        vkCmdCopyImageToBuffer(static_cast<plume::VulkanCommandList *>(list)->vk, static_cast<plume::VulkanTexture *>(i.texture.get())->vk,
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, static_cast<plume::VulkanBuffer *>(i.buffer.get())->vk, 1, &r);
        VkMemoryBarrier b = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
        b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        b.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(static_cast<plume::VulkanCommandList *>(list)->vk, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &b, 0, nullptr, 0, nullptr);
        list->barriers(RenderBarrierStage::GRAPHICS, RenderTextureBarrier(i.texture.get(), RenderTextureLayout::COLOR_WRITE));
        i.pending = true;
    }
    void save(Image &i, const char *name) {
        if (!i.pending) return;
        i.pending = false;
        const std::string path = out + "/vr" + std::to_string(shot) + "-" + std::to_string(pose) + "-" + name + ".pam";
        if (FILE *f = fopen(path.c_str(), "wb")) {
            fprintf(f, "P7\nWIDTH %u\nHEIGHT %u\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n", W, H);
            fwrite(i.buffer->map(), 4, size_t(W) * H, f);
            i.buffer->unmap();
            fclose(f);
        }
    }
public:
    TestHost() {
        out = getenv("N64VR_OUT") ? getenv("N64VR_OUT") : "/out";
        if (const char *s = getenv("N64VR_SCALE")) scale = float(atof(s));
        for (const char *p = getenv("N64VR_AT") ? getenv("N64VR_AT") : "10"; p && *p; p = strchr(p, ',') ? strchr(p, ',') + 1 : nullptr) shots.push_back(atof(p));
    }
    VrFrame beginFrame() override {
        if (!begun) { begun = true; make(); start = next = Clock::now(); }
        next += std::chrono::microseconds(16667);
        std::this_thread::sleep_until(next);
        if (next < Clock::now()) next = Clock::now();
        VrFrame f;
        f.mode = VrFrame::Mode::Stereo;
        f.eyeWidth = W;
        f.eyeHeight = H;
        const double t = std::chrono::duration<double>(Clock::now() - start).count();
        if (pose < 0 && shot < shots.size() && t >= shots[shot]) {
            pose = 0;
            printf("[n64vr] shot %zu at %.1f s: camera projections %u, HUD calls %u, VI %ux%u, workloads %llu\n", shot, t, info.cameraProjections, info.hudCalls, info.viWidth, info.viHeight, (unsigned long long)workloads);
            fflush(stdout);
        }
        eyeCalls = 0;
        return f;
    }
    void workloadArrived(const VrWorkloadInfo &i) override { info = i; workloads++; }
    void frameWeights(float &c, float &p) override { c = 1.0f; p = 1.0f; }
    void cameraGroups(uint32_t &a, uint32_t &b) const override { a = b = 0; }
    void eyeCamera(uint32_t eye, const float v[16], const float p[16], float ov[16], float op[16]) override {
        const float yaw = (pose == 2) ? 40.0f * 3.14159265f / 180.0f : 0.0f; // to the left
        const float x = ((eye ? 0.032f : -0.032f) + ((pose == 1) ? 0.1f : 0.0f)) * scale;
        const float c = cosf(yaw), s = sinf(yaw);
        // Row vectors: the point in the game's camera space, minus the eye, turned back by the head.
        // The head's right is (c, 0, -s) and its back (s, 0, c); the eyes sit along its right.
        const float hx = (pose == 2) ? x * c : x, hz = (pose == 2) ? -x * s : 0.0f;
        for (int r = 0; r < 4; r++) {
            const float w = v[r * 4 + 3];
            const float a = v[r * 4 + 0] - hx * w, b = v[r * 4 + 1], d = v[r * 4 + 2] - hz * w;
            ov[r * 4 + 0] = a * c - d * s;
            ov[r * 4 + 1] = b;
            ov[r * 4 + 2] = a * s + d * c;
            ov[r * 4 + 3] = w;
        }
        memcpy(op, p, sizeof(float) * 16);
        const float t = tanf(50.0f * 3.14159265f / 180.0f), k = fabsf(p[11]) > 0.0f ? fabsf(p[11]) : 1.0f; // 100 x 100 degrees
        op[0] = copysignf(k / t, p[0]);
        op[5] = copysignf(k / t, p[5]);
        op[8] = op[9] = 0.0f;
        if (pose == 0 && eye == 0) {
            printf("[n64vr]  camera %llu: fov %.1f x %.1f, view %s, at %.0f %.0f %.0f\n", (unsigned long long)eyeCalls, 2 * atanf(k / fabsf(p[0])) * 57.29578f, 2 * atanf(k / fabsf(p[5])) * 57.29578f,
                (fabsf(v[0] - 1) + fabsf(v[5] - 1) + fabsf(v[10] - 1) < 0.001f) ? "identity" : "set", v[12], v[13], v[14]);
            fflush(stdout);
        }
        eyeCalls++;
    }
    void recordEye(uint32_t eye, RenderCommandList *list, RenderTexture *, uint32_t, uint32_t, bool drawn) override {
        if (pose < 0 || !drawn) return;
        grab(list, images[eye]);
        if (eye == 1 && hud) grab(list, images[2]);
    }
    RenderFramebuffer *eyeFramebuffer(uint32_t eye, uint32_t *w, uint32_t *h) override {
        *w = W; *h = H;
        return images[eye].framebuffer.get();
    }
    void eyeDone(uint32_t eye, const VrEyeStats &) override {
        if (pose < 0 || !images[eye].pending) return; // the last frame's right eye reports late
        save(images[eye], eye ? "right" : "left");
        if (eye == 1) {
            save(images[2], "hud");
            if (++pose == 3) { pose = -1; shot++; }
        }
    }
    uint32_t hiddenMesh(uint32_t, const float **) override { return 0; }
    bool wantPlayerExtent(float *, float &) override { return false; }
    void playerExtent(float, float, uint32_t) override { }
    RenderFramebuffer *hudAcquire(uint32_t calls, uint64_t, uint32_t *w, uint32_t *h) override {
        hud = calls > 0;
        *w = W; *h = H;
        return hud ? images[2].framebuffer.get() : nullptr;
    }
    void hudRecorded(double, double) override { }
    void endFrame() override { }
    RenderFramebuffer *panelAcquire(RenderTexture **, uint32_t *, uint32_t *) override { return nullptr; }
    void panelRelease() override { }
    void threadExit() override { }
};
void n64vrInstall() {
    static TestHost host;
    if (getenv("N64VR_OFF") == nullptr) SetVrHost(&host);
}
