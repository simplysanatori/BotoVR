//
// RT64
//

#pragma once

#include "common/rt64_plume.h"

namespace RT64 {
    // Stands in for the swap chain when a VR host takes every picture (rt64_vr.h). It has no
    // textures and never acquires or presents. It isn't "empty": that would skip the host's panel.
    struct NoSwapChain : RenderSwapChain {
        bool present(uint32_t, RenderCommandSemaphore **, uint32_t) override { return false; }
        void wait() override { }
        bool resize() override { return true; }
        bool needsResize() const override { return false; }
        void setVsyncEnabled(bool) override { }
        bool isVsyncEnabled() const override { return false; }
        uint32_t getWidth() const override { return 640; }
        uint32_t getHeight() const override { return 480; }
        RenderTexture *getTexture(uint32_t) override { return nullptr; }
        uint32_t getTextureCount() const override { return 0; }
        bool acquireTexture(RenderCommandSemaphore *, uint32_t *) override { return false; }
        RenderWindow getWindow() const override { return {}; }
        bool isEmpty() const override { return false; }
        uint32_t getRefreshRate() const override { return 0; }
    };
};
