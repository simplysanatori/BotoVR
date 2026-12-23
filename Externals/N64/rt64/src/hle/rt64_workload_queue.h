//
// RT64
//

#pragma once

#include <array>
#include <unordered_set>

#include "common/rt64_enhancement_configuration.h"
#include "common/rt64_profiling_timer.h"
#include "common/rt64_user_configuration.h"
#include "render/rt64_framebuffer_renderer.h"
#include "render/rt64_projection_processor.h"
#include "render/rt64_raster_shader_cache.h"
#include "render/rt64_tile_processor.h"
#include "render/rt64_look_at_processor.h"
#include "render/rt64_transform_processor.h"

#include "rt64_shared_queue_resources.h"
#include "rt64_workload.h"

#if RT_ENABLED
#   include "render/rt64_raytracing_shader_cache.h"
#endif

#if RT64_VR
#   include "rt64_vr.h"
#   include "rt64_vr_hud.h"
#   include "rt64_vr_eye_slots.h"
#endif

// VR: a frame is drawn again and again while the ones aside of the next go by (threadVrIsAside), and it
// and the one before it are kept. The game still gets no further ahead than with four.
#define WORKLOAD_QUEUE_AHEAD 4
#if RT64_VR
#   define WORKLOAD_QUEUE_SIZE 8
#else
#   define WORKLOAD_QUEUE_SIZE WORKLOAD_QUEUE_AHEAD
#endif

namespace RT64 {
    struct PresentQueue;

    struct WorkloadQueue {
        struct External {
            RenderDevice *device = nullptr;
            RenderWorker *workloadGraphicsWorker = nullptr;
            BufferUploader *workloadExtrasUploader = nullptr;
            BufferUploader *workloadVelocityUploader = nullptr;
            BufferUploader *workloadTilesUploader = nullptr;
            PresentQueue *presentQueue = nullptr;
            SharedQueueResources *sharedResources = nullptr;
            RasterShaderCache *rasterShaderCache = nullptr;
            TextureCache *textureCache = nullptr;
            const ShaderLibrary *shaderLibrary = nullptr;
            UserConfiguration::GraphicsAPI createdGraphicsAPI = UserConfiguration::GraphicsAPI::OptionCount;
#       if RT_ENABLED
            const RenderTexture *blueNoiseTexture = nullptr;
            RaytracingShaderCache *rtShaderCache = nullptr;
#       endif
        };

        struct WorkloadConfiguration {
            hlslpp::float2 resolutionScale = 1.0f;
            uint32_t downsampleMultiplier = 1;
            bool raytracingEnabled = false;
            float aspectRatioSource = 1.0f;
            float aspectRatioTarget = 1.0f;
            float aspectRatioScale = 1.0f;
            float extAspectPercentage = 1.0f;
            uint32_t targetRate = 0;
            bool postBlendNoise = false;
            bool postBlendNoiseNegative = false;
        };

        External ext;
        std::array<Workload, WORKLOAD_QUEUE_SIZE> workloads;
        int threadCursor;
        int writeCursor;
        int barrierCursor;
        std::mutex cursorMutex;
        std::condition_variable cursorCondition;
        uint64_t workloadId;
        uint64_t lastPresentId;
        std::mutex workloadIdMutex;
        std::condition_variable workloadIdCondition;
        std::thread *renderThread = nullptr;
        std::thread *idleThread = nullptr;
        bool idleActive = false;
        std::mutex idleMutex;
        std::condition_variable idleCondition;
        std::mutex workerMutex;
        std::mutex threadMutex;
        std::atomic<bool> threadsRunning = false;
        std::atomic<bool> rtEnabled = false;
        std::atomic<bool> ubershadersOnly = false;
        std::atomic<bool> ubershadersVisible = false;
        std::unique_ptr<FramebufferRenderer> framebufferRenderer;
        std::unique_ptr<RenderFramebufferManager> renderFramebufferManager;
        TileProcessor tileProcessor;
        LookAtProcessor lookAtProcessor;
        TransformProcessor transformProcessor;
        ProjectionProcessor projectionProcessor;
        std::unique_ptr<RSPProcessor> rspProcessor;
        std::unique_ptr<VertexProcessor> vertexProcessor;
        std::unique_ptr<RenderTarget> dummyDepthTarget;
        std::unique_ptr<RenderQueryPool> queryPool;
        FramebufferChangePool scratchFbChangePool;
        ProfilingTimer rendererCPUProfiler = ProfilingTimer(120);
        ProfilingTimer rendererGPUProfiler = ProfilingTimer(120);
        ProfilingTimer matchingProfiler = ProfilingTimer(120);
        ProfilingTimer workloadProfiler = ProfilingTimer(120);
        std::array<GameFrame, 2> gameFrames;
        uint32_t prevFrameIndex = uint32_t(gameFrames.size()) - 1;
        uint32_t curFrameIndex = 0;

#   if RT64_VR
        // VR host (rt64_vr.h). When one is set at setup, the workload thread runs renderThreadLoopVR.
        VrHost *vrHost = nullptr;
        VrFrame vrFrame;
        VrWorkloadInfo vrInfo;
        int32_t vrEye = -1;
        std::unique_ptr<RenderTarget> vrRightEyeTarget;
        // flatPair: the right eye's image for each of the game's framebuffers, by its render target
        // key. The present thread shows it with the framebuffer. Under sharedResources->workloadMutex.
        struct VrRightImage {
            std::unique_ptr<RenderTarget> target;
            uint32_t address = 0;
            bool drawn = false;  // it belongs to what the framebuffer holds now
        };
        static constexpr size_t VrRightImagesMax = 8;
        std::unordered_map<uint64_t, VrRightImage> vrRightImages;
        // The right eye's depth for each of the game's depth images, by its render target key.
        std::unordered_map<uint64_t, std::unique_ptr<RenderTarget>> vrRightDepths;
        // The game's color images that an eye pass has drawn into the rim of.
        std::unordered_set<const RenderTarget *> vrOpenedTargets;
        // The caller of threadRenderFrame has that mutex already.
        bool vrManagerLocked = false;
        // All of them, or those of the framebuffers that a workload draws to, except one.
        void threadVrForgetRightImages(const Workload *workload = nullptr, uint32_t exceptAddress = 0);
        void threadVrFindSky(Workload &workload) const;
        void threadVrFindFlatSky(Workload &workload);
        // Some games send clears in workloads of their own. While a scene is held, those are drawn once
        // and don't take its place.
        static constexpr uint32_t VrAsidesMax = 2;
        GameFrame vrAsideFrame;
        uint32_t vrAsides = 0;           // since the scene
        uint32_t vrSceneCameras = 0;
        // Others draw a scene in several, or the text over it. Those are flat while they do.
        static constexpr uint32_t VrSplitEnough = 20;
        uint32_t vrSplitCount = 0;
        bool vrSplit = false;
        uint32_t vrSceneAddress = 0;
        uint64_t vrScenePresentId = 0;
        bool vrSceneTurns = false;
        bool threadVrIsSplit(const Workload &workload, uint32_t mainColorAddress);
        bool threadVrIsStill(const Workload &workload, const RenderTargetKey &targetKey) const;
        bool threadVrIsAside(const Workload &workload, const RenderTargetKey &targetKey) const;
        void threadVrMoveBarrier(int heldCursor);
        // What earlier workloads have cleared for this one: each eye starts with it clear.
        std::unordered_set<uint32_t> vrFilled;
        std::unordered_set<uint32_t> vrAsideFilled;
        uint32_t vrStartColor = 0;
        uint32_t vrStartDepth = 0;
        void threadVrTrackClears(const Workload &workload, uint32_t mainColorAddress, bool aside);
        float threadVrNearDistance(const Workload &workload) const;
        // Null when there is none for what the framebuffer holds.
        RenderTarget *vrRightImage(const RenderTargetKey &key);
        VrEyeStats vrLastEyeStats;
        // The last eye pass of a display frame is submitted without waiting (RT64_VR_DEFER_WAIT=0
        // waits as before); threadVrFinishSubmission waits for it after the next xrWaitFrame.
        bool vrDeferSubmission = false;
        bool vrPendingFinish = false;
        bool vrPendingPassTimes = false;
        int32_t vrPendingEye = -1;
        VrEyeStats vrPendingStats;
        void threadVrFinishSubmission();
        struct VrEyeSlot {
            std::unique_ptr<RenderCommandList> commandList;
            std::unique_ptr<RenderCommandFence> commandFence;
            std::unique_ptr<FramebufferRenderer> renderer;
            std::unique_ptr<RenderFramebufferManager> framebufferManager;
            std::unique_ptr<RSPProcessor> rspProcessor;
            std::unique_ptr<VertexProcessor> vertexProcessor;
            std::unique_ptr<RenderQueryPool> queries;
            std::unique_ptr<RenderQueryPool> passQueries;
            DrawBuffers drawBuffers;
            OutputBuffers outputBuffers;
            FramebufferChangePool scratchChanges;
            FramebufferChangePool operationChanges;
            std::vector<std::unique_ptr<ReinterpretDescriptorSet>> reinterpretSets;
            uint32_t reinterpretCount = 0;
            std::unordered_map<uint32_t, std::unique_ptr<NativeTarget>> nativeTargets;
            std::unique_ptr<VrHiddenMask> hiddenMask;
            std::unique_ptr<VrEyeCopier> eyeCopier;
            VrPassMarks passMarks;
            VrEyeStats stats;
            uint32_t workloadIndex = 0;
        };
        VrEyeSlotRing vrEyeSlotRing;
        std::array<std::unique_ptr<VrEyeSlot>, VrEyeSlotRing::MaxFrameSlots * 2> vrEyeSlots;
        std::unique_ptr<BufferUploader> vrDrawUploader;
        VrEyeSlot *vrActiveSlot = nullptr;
        uint32_t vrActiveSlotIndex = 0;
        std::recursive_mutex vrSubmissionMutex;
        void threadVrSetupEyeSlots();
        double threadVrRetireEyeSlot(uint32_t index, bool wait);
        double threadVrDrainEyeSlots();
        void threadVrPollEyeSlots();
        void threadVrSwapEyeSlot(uint32_t index, Workload &workload);
        void threadVrUploadEyeInputs(Workload &workload);
        uint64_t threadVrEyeBufferBytes() const;
        // May be called by the present queue while it owns sharedResources->workloadMutex.
        // Waits without resetting fences or calling the workload-thread host callbacks.
        void waitForVrResourceUsers(bool resetFramebuffers = false);
        // RT64_VR_PASS_TIMES: timestamps at every render pass break, logged every 600th frame.
        std::unique_ptr<RenderQueryPool> vrPassMarkPool;
        uint64_t vrPassMarkFrames = 0;
        // Per game call of the held workload: where it is drawn in VR (VrCallClass).
        enum VrCallClass : uint8_t { VrCallEye = 0, VrCallHud = 1, VrCallOffscreen = 2, VrCallBackdrop = 3, VrCallBlanking = 4 };
        enum class VrPass { None, Eye };
        std::vector<uint8_t> vrCallClass;
        uint64_t vrHudParts[7] = {};
        bool vrLogHudCalls = false;
        uint64_t vrClassifyCount = 0;
        VrPass vrPass = VrPass::None;
        // A Hud frame's pass (VrFrame::Mode::Hud): the main image without the HUD, and the HUD image.
        bool vrHudOnlyPass = false;
        bool vrHudCleared = false;
        std::unique_ptr<RenderTarget> vrHudTarget[2];
        std::unique_ptr<RenderTarget> vrHudDepthTarget;
        // The 2D picture behind the world (VrCallBackdrop), drawn once for a game frame and shown to
        // both eyes at infinity: the framebuffer pair of its last call (-1: none), and where it is in
        // the frame (0..1, y down).
        int32_t vrBackdropPair = -1;
        bool vrBackdropDrawn = false;
        float vrBackdropRect[4] = {};
        // Null for the whole eye.
        FixedRect vrBackdropWindow;
        std::unique_ptr<RenderTarget> vrBackdropTarget;
        std::unique_ptr<RenderTarget> vrBackdropDepthTarget;
        std::unique_ptr<VrBackdrop> vrBackdrop;
        bool vrBackdropFailed = false;
        std::unique_ptr<VrHudSolver> vrHudSolver;
        std::unique_ptr<VrEyeCopier> vrEyeCopier;
        std::unique_ptr<VrHiddenMask> vrHiddenMask;
        bool vrHiddenMaskFailed = false;
        bool vrMaskDrawn = false;
        bool vrEyeCopierFailed = false;
        bool vrHudSolverFailed = false;
        RenderFramebuffer *vrHudFramebuffer = nullptr;
        // About as wide as the HUD is drawn, whatever the size of the eyes.
        static constexpr uint32_t VrHudWidth = 1280;
        // Pixels of vrHudTarget for one of the game's, and the part of it that is the game's frame.
        uint32_t vrHudScale = 1;
        uint32_t vrHudFrameWidth = 0;
        uint32_t vrHudFrameHeight = 0;
        uint32_t vrHudWidth = 0;
        uint32_t vrHudHeight = 0;
        // The left eye's pass also draws the HUD (into vrHudTarget, solved into vrHudFramebuffer).
        bool vrHudInPass() const { return ((vrEye == 0) || vrHudOnlyPass) && (vrHudFramebuffer != nullptr) && (vrHudTarget[0] != nullptr) && (vrHudTarget[1] != nullptr) && (vrHudSolver != nullptr); }
#   endif

        WorkloadQueue();
        ~WorkloadQueue();
        void reset();
        void stop();
        void advanceToNextWorkload();
        void repeatLastWorkload();
        uint32_t previousWriteCursor() const;
        void waitForIdle();
        void waitForWorkloadId(uint64_t waitId);
        void setup(const External &ext);
        void updateMultisampling();
        void threadConfigurationUpdate(hlslpp::uint2 viFbSize, WorkloadConfiguration &workloadConfig);
        void threadConfigurationValidate();
        void threadRenderFrame(GameFrame &curFrame, const GameFrame &prevFrame, const WorkloadConfiguration &workloadConfig,
            const DebuggerRenderer &debuggerRenderer, const DebuggerCamera &debuggerCamera, float curFrameWeight, float prevFrameWeight,
            float deltaTimeMs, RenderTargetKey overrideTargetKey, int32_t overrideTargetFbPairIndex, RenderTarget *overrideTarget,
            uint32_t overrideTargetModifier, bool uploadVelocity, bool uploadExtras, bool interpolateTiles, bool interpolateLookAts);

        void threadAdvanceBarrier();
        void threadAdvanceWorkloadId(uint64_t newWorkloadId);
        void renderThreadLoop();
#   if RT64_VR
        void renderThreadLoopVR();
        void threadDetectInterpolationTarget(const Workload &workload, RenderTargetKey &targetKey, int32_t &targetFbPairIndex);
        void threadVrFindOwnViews(Workload &workload, uint32_t mainColorAddress) const;
        void threadVrClassifyCamera(const Workload &workload, uint32_t mainColorAddress);
        void threadVrClassifyCalls(const Workload &workload, uint32_t mainColorAddress, const uint32_t cameraGroups[2]);
        void threadVrFindBackdrop(const Workload &workload, uint32_t mainColorAddress, const uint32_t cameraGroups[2]);
        void threadVrLogProjections(const Workload &workload, uint32_t mainColorAddress, const uint32_t cameraGroups[2]);
#   endif
        void idleThreadLoop();
    };
};
