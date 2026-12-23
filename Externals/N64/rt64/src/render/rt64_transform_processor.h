//
// RT64
//

#pragma once

#include "rt64_buffer_uploader.h"

#if RT64_VR
#include "shared/rt64_vr_billboard.h"
#endif

namespace RT64 {
    struct DrawData;
    struct GameFrame;
    struct WorkloadQueue;

    struct TransformProcessor {
        std::unique_ptr<BufferUploader> bufferUploader;
        std::vector<BufferUploader::Upload> uploads;

        struct ProcessParams {
            RenderWorker *worker = nullptr;
            WorkloadQueue *workloadQueue = nullptr;
            GameFrame *curFrame = nullptr;
            const GameFrame *prevFrame = nullptr;
            float curFrameWeight = 1.0f;
            float prevFrameWeight = 0.0f;
#       if RT64_VR
            // Eye pass: model matrices in these groups face the workload's billboard viewpoint
            // after interpolation (rt64_vr_billboard.h).
            const VrBillboardGroup *vrBillboardGroups = nullptr;
            uint32_t vrBillboardGroupCount = 0;
#       endif
        };

        TransformProcessor();
        ~TransformProcessor();
        void setup(RenderWorker *worker);
        void process(const ProcessParams &p);
        void upload(const ProcessParams &p);
#   if RT64_VR
        static void faceBillboards(const ProcessParams &p, DrawData &drawData);
#   endif
    };
};