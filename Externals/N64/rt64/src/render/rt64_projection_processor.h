//
// RT64
//

#pragma once

#include "hle/rt64_game_frame.h"
#include "hle/rt64_framebuffer_pair.h"

#include "rt64_buffer_uploader.h"

namespace RT64 {
    struct ProjectionProcessor {
        std::unique_ptr<BufferUploader> bufferUploader;
        std::vector<BufferUploader::Upload> uploads;
#   if RT64_VR
        bool vrLogPass = false;
#   endif

        struct ProcessParams {
            RenderWorker *worker = nullptr;
            WorkloadQueue *workloadQueue = nullptr;
            GameFrame *curFrame = nullptr;
            const GameFrame *prevFrame = nullptr;
            float curFrameWeight = 1.0f;
            float prevFrameWeight = 0.0f;
            float aspectRatioScale = 1.0f;
#       if RT64_VR
            // Eye pass: camera projections take the host's eye camera. With both groups 0, every
            // perspective projection drawn into the main color image is the camera.
            int32_t vrEye = -1;
            uint32_t vrMainColorAddress = 0;
            uint32_t vrCameraGroups[2] = {};
#       endif
        };

        ProjectionProcessor();
        ~ProjectionProcessor();
        void setup(RenderWorker *worker);
        void process(const ProcessParams &p);
        void processScene(const ProcessParams &p, const GameScene &scene, size_t sceneIndex);
        void upload(const ProcessParams &p);
#   if RT64_VR
        static bool isVrCamera(const Workload &workload, const RT64::FramebufferPair &fbPair, const Projection &proj, uint32_t mainColorAddress, const uint32_t cameraGroups[2]);
#   endif
    };
};