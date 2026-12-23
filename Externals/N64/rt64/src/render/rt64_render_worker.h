//
// RT64
//

#pragma once

#include "common/rt64_plume.h"
#if RT64_VR
#   include <functional>
#endif

namespace RT64 {
#if RT64_VR
    struct NativeTarget;
#endif
    struct RenderWorker {
        RenderDevice *device = nullptr;
        std::string name;
        std::unique_ptr<RenderCommandQueue> commandQueue;
        std::unique_ptr<RenderCommandList> commandList;
        std::unique_ptr<RenderCommandFence> commandFence;
#if RT64_VR
        // Only the VR workload worker installs these. Shared images need a drain on growth;
        // native framebuffer uploads use the currently acquired eye slot's scratch buffers.
        std::function<void()> beforeResourceReset;
        std::function<NativeTarget &(uint32_t)> nativeTargetForEye;
#endif

        RenderWorker(RenderDevice *device, const std::string &name, RenderCommandListType commandListType);
        ~RenderWorker();
        void execute();
        void wait();
    };

    // RAII convenience class for aiding opening, closing and execution of command lists inside a scope.

    struct RenderWorkerExecution {
        RenderWorker *worker;

        RenderWorkerExecution(RenderWorker *worker);
        ~RenderWorkerExecution();
    };
};
