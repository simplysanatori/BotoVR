//
// RT64
//

#include "rt64_workload_queue.h"

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <map>

#include "common/rt64_thread.h"

#include "rt64_present_queue.h"

#if RT64_VR
#   include <cstring>
#   include "plume_vulkan.h"
#endif

#define ENABLE_HIGH_RESOLUTION_RENDERER 1

namespace RT64 {
    // WorkloadQueue

    WorkloadQueue::WorkloadQueue() {
        reset();
    }

    WorkloadQueue::~WorkloadQueue() {
        stop();
    }

    void WorkloadQueue::stop() {
        // Under the locks, or a thread that has just looked at the flag sleeps through the call.
        {
            const std::scoped_lock lock(cursorMutex, idleMutex, workloadIdMutex);
            threadsRunning = false;
        }

        cursorCondition.notify_all();
        idleCondition.notify_all();

        if (renderThread != nullptr) {
            renderThread->join();
            delete renderThread;
            renderThread = nullptr;
        }

        if (idleThread != nullptr) {
            idleThread->join();
            delete idleThread;
            idleThread = nullptr;
        }

        workloadIdCondition.notify_all();
    }

    void WorkloadQueue::reset() {
        for (Workload &w : workloads) {
            w.reset();
        }

        threadCursor = 0;
        writeCursor = 0;
        barrierCursor = int(workloads.size()) - 1;
        workloadId = 0;
        lastPresentId = 0;
    }

    void WorkloadQueue::advanceToNextWorkload() {
        int nextWriteCursor = (writeCursor + 1) % workloads.size();

        // Stall the thread until the barrier is lifted if we're trying to write on a workload being used by the GPU.
        bool waitForBarrier;
        do {
            const std::scoped_lock lock(cursorMutex);
            waitForBarrier = (nextWriteCursor == barrierCursor);
        } while (waitForBarrier);

        // Modify the cursor and notify anything waiting on the queue.
        {
            const std::scoped_lock lock(cursorMutex);
            writeCursor = nextWriteCursor;
        }

        cursorCondition.notify_all();
    }

    void WorkloadQueue::repeatLastWorkload() {
        {
            const std::scoped_lock lock(cursorMutex);
            threadCursor = previousWriteCursor();
        }

        cursorCondition.notify_all();
    }

    uint32_t WorkloadQueue::previousWriteCursor() const {
        if (writeCursor > 0) {
            return writeCursor - 1;
        }
        else {
            return uint32_t(workloads.size()) - 1;
        }
    }

    void WorkloadQueue::waitForIdle() {
        std::unique_lock<std::mutex> threadLock(threadMutex);
#   if RT64_VR
        if ((vrHost != nullptr) && vrEyeSlotRing.enabled()) {
            // CPU recording can now finish before GPU execution. Idle callers may destroy
            // shared render targets or shader state, so include the submitted slot users.
            const std::scoped_lock managerLock(ext.sharedResources->workloadMutex);
            waitForVrResourceUsers(true);
        }
#   endif
    }

    void WorkloadQueue::waitForWorkloadId(uint64_t waitId) {
        std::unique_lock<std::mutex> workloadLock(workloadIdMutex);
        workloadIdCondition.wait(workloadLock, [&]() {
            return (waitId <= workloadId) || !threadsRunning;
        });
    }

    void WorkloadQueue::setup(const External &ext) {
        this->ext = ext;

        rspProcessor = std::make_unique<RSPProcessor>(ext.device);
        vertexProcessor = std::make_unique<VertexProcessor>(ext.device);
        framebufferRenderer = std::make_unique<FramebufferRenderer>(ext.workloadGraphicsWorker, true, ext.createdGraphicsAPI, ext.shaderLibrary);
        renderFramebufferManager = std::make_unique<RenderFramebufferManager>(ext.device);
#   if RT64_VR
        // The third timestamp follows the VR eye copy.
        queryPool = ext.device->createQueryPool(3);
        if (getenv("RT64_VR_PASS_TIMES") != nullptr) {
            vrPassMarkPool = ext.device->createQueryPool(128);
        }
#   else
        queryPool = ext.device->createQueryPool(2);
#   endif

        projectionProcessor.setup(ext.workloadGraphicsWorker);
        transformProcessor.setup(ext.workloadGraphicsWorker);
        tileProcessor.setup(ext.workloadGraphicsWorker);
        lookAtProcessor.setup(ext.workloadGraphicsWorker);

        threadsRunning = true;
#   if RT64_VR
        // With a VR host the display paces this thread, and the idle keep-alive is not needed.
        vrHost = GetVrHost();
        if (vrHost != nullptr) {
            threadVrSetupEyeSlots();
            renderThread = new std::thread(&WorkloadQueue::renderThreadLoopVR, this);
            return;
        }
#   endif

        renderThread = new std::thread(&WorkloadQueue::renderThreadLoop, this);
        idleThread = new std::thread(&WorkloadQueue::idleThreadLoop, this);
    }

    void WorkloadQueue::updateMultisampling() {
#   if RT64_VR
        waitForVrResourceUsers();
        for (auto &slot : vrEyeSlots) {
            if (slot != nullptr) {
                slot->framebufferManager->destroyAll();
                slot->renderer->updateMultisampling();
            }
        }
#   endif
        renderFramebufferManager->destroyAll();
        dummyDepthTarget.reset();
        framebufferRenderer->updateMultisampling();
    }

    void WorkloadQueue::threadConfigurationUpdate(hlslpp::uint2 viFbSize, WorkloadConfiguration &workloadConfig) {
        const std::scoped_lock lock(ext.sharedResources->configurationMutex);
        const bool sizeChanged = ext.sharedResources->swapChainSizeChanged;
        ext.sharedResources->swapChainSizeChanged = false;
        
        // Retrieve the reference height to be used for determining the resolution scale. Impose a minimum in case
        // the game is using too small of a portion of the VI.
        const uint32_t MinimumReferenceHeight = 60;
        const uint32_t referenceHeight = (viFbSize[1] > 0) ? std::max(viFbSize[1], MinimumReferenceHeight) : 240;

        // Compute the aspect ratio to be used for the frame.
        workloadConfig.aspectRatioSource = (viFbSize[1] > 0) ? float(viFbSize[0]) / float(viFbSize[1]) : (4.0f / 3.0f);

        const auto ratioMode = ext.sharedResources->userConfig.aspectRatio;
        switch (ratioMode) {
        case UserConfiguration::AspectRatio::Expand:
            if ((ext.sharedResources->swapChainWidth > 0) && (ext.sharedResources->swapChainHeight > 0)) {
                const float derivedRatioTarget = float(ext.sharedResources->swapChainWidth) / float(ext.sharedResources->swapChainHeight);
                workloadConfig.aspectRatioTarget = std::max(derivedRatioTarget, workloadConfig.aspectRatioSource);
            }
            else {
                workloadConfig.aspectRatioTarget = workloadConfig.aspectRatioSource;
            }

            break;
        case UserConfiguration::AspectRatio::Manual:
            workloadConfig.aspectRatioTarget = float(ext.sharedResources->userConfig.aspectTarget);
            break;
        case UserConfiguration::AspectRatio::Original:
        default:
            workloadConfig.aspectRatioTarget = workloadConfig.aspectRatioSource;
            break;
        }

        // Compute the extended GBI aspect ratio percentage to be used for the frame.
        const auto extRatioMode = ext.sharedResources->userConfig.extAspectRatio;
        switch (extRatioMode) {
        case UserConfiguration::AspectRatio::Expand:
            workloadConfig.extAspectPercentage = 1.0f;
            break;
        case UserConfiguration::AspectRatio::Manual:
            if ((ext.sharedResources->swapChainWidth > 0) && (ext.sharedResources->swapChainHeight > 0)) {
                const float reducedExtTarget = float(ext.sharedResources->userConfig.extAspectTarget) - workloadConfig.aspectRatioSource;
                const float reducedDisplayTarget = workloadConfig.aspectRatioTarget - workloadConfig.aspectRatioSource;
                if ((reducedExtTarget > 0.0f) && (reducedDisplayTarget > 0.0f)) {
                    workloadConfig.extAspectPercentage = std::clamp((reducedExtTarget / reducedDisplayTarget), 0.0f, 1.0f);
                }
                else {
                    workloadConfig.extAspectPercentage = 0.0f;
                }
            }
            else {
                workloadConfig.extAspectPercentage = 0.0f;
            }

            break;
        case UserConfiguration::AspectRatio::Original:
        default:
            workloadConfig.extAspectPercentage = 0.0f;
            break;
        }

        // Compute the resolution scaling to be used for the frame.
        float resolutionMultiplier;
        const auto resolutionMode = ext.sharedResources->userConfig.resolution;
        switch (resolutionMode) {
        case UserConfiguration::Resolution::WindowIntegerScale:
            if (ext.sharedResources->swapChainHeight > 0) {
                resolutionMultiplier = std::max(float((ext.sharedResources->swapChainHeight + referenceHeight - 1) / referenceHeight), 1.0f);
            }
            else {
                resolutionMultiplier = 1.0f;
            }

            break;
        case UserConfiguration::Resolution::Manual:
            resolutionMultiplier = float(ext.sharedResources->userConfig.resolutionMultiplier);
            break;
        case UserConfiguration::Resolution::Original:
        default:
            resolutionMultiplier = 1.0f;
            break;
        }

        uint32_t msaaSampleCount = ext.sharedResources->userConfig.msaaSampleCount();

        // Build the resolution scale vector from the configuration.
        workloadConfig.aspectRatioScale = workloadConfig.aspectRatioTarget / workloadConfig.aspectRatioSource;
        workloadConfig.resolutionScale = { resolutionMultiplier * workloadConfig.aspectRatioScale, resolutionMultiplier };
        workloadConfig.downsampleMultiplier = ext.sharedResources->userConfig.downsampleMultiplier;

#   if RT64_VR
        // VR: the eye passes render the main color image at the eye's size, stretched (the eye's
        // projection supplies the frustum, so there is no aspect correction), and flat renders
        // at the panel's height in the original aspect.
        if ((vrHost != nullptr) && (vrFrame.mode != VrFrame::Mode::None)) {
            const float viWidth = (viFbSize[0] > 0) ? float(viFbSize[0]) : 320.0f;
            const float viHeight = (viFbSize[1] > 0) ? float(viFbSize[1]) : 240.0f;
            workloadConfig.aspectRatioTarget = workloadConfig.aspectRatioSource;
            workloadConfig.aspectRatioScale = 1.0f;
            workloadConfig.extAspectPercentage = 0.0f;
            workloadConfig.downsampleMultiplier = 1;
            if (((vrFrame.mode == VrFrame::Mode::Stereo) || (vrFrame.mode == VrFrame::Mode::Hud)) && (vrFrame.eyeWidth > 0) && (vrFrame.eyeHeight > 0)) {
                workloadConfig.resolutionScale = { float(vrFrame.eyeWidth) / viWidth, float(vrFrame.eyeHeight) / viHeight };
            }
            else if (vrFrame.flatHeight > 0) {
                const float scale = float(vrFrame.flatHeight) / viHeight;
                workloadConfig.resolutionScale = { scale, scale };
            }
        }
#   endif
        ext.sharedResources->resolutionScale = workloadConfig.resolutionScale;

        // Find the target refresh rate from the configuration.
        const auto refreshRate = ext.sharedResources->userConfig.refreshRate;
        switch (refreshRate) {
        case UserConfiguration::RefreshRate::Display:
            workloadConfig.targetRate = ext.sharedResources->swapChainRate;
            break;
        case UserConfiguration::RefreshRate::Manual:
            workloadConfig.targetRate = ext.sharedResources->userConfig.refreshRateTarget;

            // Limit the target rate to the rate detected by the swap chain.
            if ((ext.sharedResources->swapChainRate > 0) && (workloadConfig.targetRate > ext.sharedResources->swapChainRate)) {
                workloadConfig.targetRate = ext.sharedResources->swapChainRate;
            }

            break;
        case UserConfiguration::RefreshRate::Original:
        default:
            workloadConfig.targetRate = 0;
            break;
        }

        // Store the rate that was chosen for the configuration.
        ext.sharedResources->targetRate = workloadConfig.targetRate;

#   if RT_ENABLED
        workloadConfig.raytracingEnabled = rtEnabled;

        if (workloadConfig.raytracingEnabled && (ext.sharedResources->rtConfigChanged || ext.sharedResources->fbConfigChanged || sizeChanged)) {
            // Only load the RT pipeline if the device supports it.
             if (ext.device->getCapabilities().raytracing && !ext.rtShaderCache->isSetup()) {
                 ext.rtShaderCache->setup();
            }

            framebufferRenderer->setRaytracingConfig(ext.sharedResources->rtConfig, ext.sharedResources->fbConfigChanged || sizeChanged);
            ext.sharedResources->rtConfigChanged = false;
        }
#   endif
        
        workloadConfig.postBlendNoise = ext.sharedResources->emulatorConfig.dither.postBlendNoise;
        workloadConfig.postBlendNoiseNegative = ext.sharedResources->emulatorConfig.dither.postBlendNoiseNegative;
        
        if (ext.sharedResources->fbConfigChanged || sizeChanged) {
#       if RT64_VR
            threadVrDrainEyeSlots();
            for (auto &slot : vrEyeSlots) {
                if (slot != nullptr) {
                    slot->framebufferManager->destroyAll();
                    if (slot->eyeCopier != nullptr) slot->eyeCopier->invalidateSources();
                }
            }
            if (vrEyeCopier != nullptr) vrEyeCopier->invalidateSources();
            if (vrHudSolver != nullptr) vrHudSolver->invalidateSources();
            if (vrBackdrop != nullptr) vrBackdrop->invalidateSources();
#       endif
            {
                // Wait until the other queue has stopped using the interpolated color targets.
                std::unique_lock<std::mutex> interpolatedLock(ext.sharedResources->interpolatedMutex);
                InterpolatedFrameCounters &curFrameCounters = ext.sharedResources->interpolatedFrames[ext.sharedResources->interpolatedFramesIndex];
                ext.sharedResources->interpolatedCondition.wait(interpolatedLock, [&]() {
                    return curFrameCounters.presented >= curFrameCounters.available;
                });
            }

            std::scoped_lock<std::mutex> managerLock(ext.sharedResources->managerMutex);
            FramebufferManager &fbManager = ext.sharedResources->framebufferManager;
            RenderTargetManager &targetManager = ext.sharedResources->renderTargetManager;
            renderFramebufferManager->destroyAll();
            targetManager.destroyAll();
            fbManager.destroyAllTileCopies();
            ext.sharedResources->fbConfigChanged = false;
            ext.sharedResources->interpolatedColorTargets.clear();
        }

        if (ext.sharedResources->userConfigChanged) {
            idleMutex.lock();
            idleActive = ext.sharedResources->userConfig.idleWorkActive;
            idleMutex.unlock();
            idleCondition.notify_all();
        }
    }

    void WorkloadQueue::threadConfigurationValidate() {
        const std::scoped_lock lock(ext.sharedResources->configurationMutex);
        if (ext.sharedResources->userConfigChanged) {
            ext.sharedResources->newConfigValidated = true;
            ext.sharedResources->userConfigChanged = false;
        }
    }
    
    void WorkloadQueue::threadRenderFrame(GameFrame &curFrame, const GameFrame &prevFrame, const WorkloadConfiguration &workloadConfig,
        const DebuggerRenderer &debuggerRenderer, const DebuggerCamera &debuggerCamera, float curFrameWeight, float prevFrameWeight,
        float deltaTimeMs, RenderTargetKey overrideTargetKey, int32_t overrideTargetFbPairIndex, RenderTarget *overrideTarget,
        uint32_t overrideTargetModifier, bool uploadVelocity, bool uploadExtras, bool interpolateTiles, bool interpolateLookAts)
    {
#   if ENABLE_HIGH_RESOLUTION_RENDERER
#   if RT64_VR
        // A slot pass holds the manager mutex while swapping its resources in and out.
        std::unique_lock<std::mutex> managerLock(ext.sharedResources->workloadMutex, std::defer_lock);
        if ((vrActiveSlot == nullptr) && !vrManagerLocked) {
            managerLock.lock();
        }
#   else
        std::scoped_lock<std::mutex> managerLock(ext.sharedResources->workloadMutex);
#   endif
        FramebufferManager &fbManager = ext.sharedResources->framebufferManager;
        RenderTargetManager &targetManager = ext.sharedResources->renderTargetManager;
        const bool usingMSAA = (targetManager.multisampling.sampleCount > 1);

        rendererCPUProfiler.start();
#   if RT64_VR
        ElapsedTimer vrRecordTimer;
#   endif

        const bool aspectRatioAdjustment = (abs(workloadConfig.aspectRatioScale - 1.0f) > 1e-6f);
#   if RT64_VR
        threadVrFinishSubmission();
        if (vrActiveSlot != nullptr) {
            assert(curFrame.workloads.size() == 1);
            threadVrUploadEyeInputs(workloads[curFrame.workloads[0]]);
        }
        vrHudCleared = false;
        vrMaskDrawn = false;
        const bool processProjections = aspectRatioAdjustment || prevFrame.matched || curFrame.isDebuggerCameraEnabled(*this) || (vrEye >= 0);
#   else
        const bool processProjections = aspectRatioAdjustment || prevFrame.matched|| curFrame.isDebuggerCameraEnabled(*this);
#   endif
        bool uploadProjections = false;
        if (processProjections) {
            ProjectionProcessor::ProcessParams projParams;
            projParams.worker = ext.workloadGraphicsWorker;
            projParams.workloadQueue = this;
            projParams.curFrame = &curFrame;
            projParams.prevFrame = &prevFrame;
            projParams.curFrameWeight = curFrameWeight;
            projParams.prevFrameWeight = prevFrameWeight;
            projParams.aspectRatioScale = workloadConfig.aspectRatioScale;
#       if RT64_VR
            if ((vrHost != nullptr) && (vrEye >= 0)) {
                projParams.vrEye = vrEye;
                projParams.vrMainColorAddress = vrInfo.mainColorAddress;
                projParams.vrOpenRim = (vrPass == VrPass::Eye);
                if (vrInfo.cameraFromGroup) {
                    vrHost->cameraGroups(projParams.vrCameraGroups[0], projParams.vrCameraGroups[1]);
                }
            }
#       endif
            projectionProcessor.process(projParams);
            projectionProcessor.upload(projParams);
            uploadProjections = true;
        }

#   if RT64_VR
        // Eye passes with billboards always process the transforms: the billboards are turned there.
        const VrBillboardGroup *vrBillboardGroups = nullptr;
        const uint32_t vrBillboardGroupCount = ((vrHost != nullptr) && (vrEye >= 0)) ? vrHost->billboardGroups(&vrBillboardGroups) : 0;
        bool vrMovesSky = false;
        for (uint32_t w : curFrame.workloads) {
            const DrawData &skyData = workloads[w].drawData;
            vrMovesSky = vrMovesSky || ((vrEye >= 0) && (!skyData.vrSkyTransforms.empty() || !skyData.vrFlatSkyTransforms.empty()));
        }

        const bool processTransforms = prevFrame.matched || vrMovesSky || ((vrBillboardGroupCount > 0) && (vrBillboardGroups != nullptr));
#   else
        const bool processTransforms = prevFrame.matched;
#   endif
        bool uploadTransforms = false;
        if (processTransforms) {
            TransformProcessor::ProcessParams transformParams;
            transformParams.worker = ext.workloadGraphicsWorker;
            transformParams.workloadQueue = this;
            transformParams.curFrame = &curFrame;
            transformParams.prevFrame = &prevFrame;
            transformParams.curFrameWeight = curFrameWeight;
            transformParams.prevFrameWeight = prevFrameWeight;
#       if RT64_VR
            if (vrBillboardGroups != nullptr) {
                transformParams.vrBillboardGroups = vrBillboardGroups;
                transformParams.vrBillboardGroupCount = vrBillboardGroupCount;
            }
#       endif
            transformProcessor.process(transformParams);
            transformProcessor.upload(transformParams);
            uploadTransforms = true;
        }
#   if RT64_VR
        else if (vrActiveSlot != nullptr) {
            // Fresh slots also need the un-interpolated model matrices when no previous
            // frame exists. The original workload's input buffers are left untouched.
            TransformProcessor::ProcessParams transformParams;
            transformParams.worker = ext.workloadGraphicsWorker;
            transformParams.workloadQueue = this;
            transformParams.curFrame = &curFrame;
            transformProcessor.upload(transformParams);
            uploadTransforms = true;
        }
#   endif

        bool uploadTiles = false;
        if (interpolateTiles) {
            TileProcessor::ProcessParams tileParams;
            tileParams.worker = ext.workloadGraphicsWorker;
            tileParams.workloadQueue = this;
            tileParams.curFrame = &curFrame;
            tileParams.prevFrame = &prevFrame;
            tileParams.curFrameWeight = curFrameWeight;
            tileParams.prevFrameWeight = prevFrameWeight;
            tileProcessor.process(tileParams);
            tileProcessor.upload(tileParams);
            uploadTiles = true;
        }

        bool uploadLookAts = false;
        if (interpolateLookAts) {
            LookAtProcessor::ProcessParams lookAtParams;
            lookAtParams.worker = ext.workloadGraphicsWorker;
            lookAtParams.workloadQueue = this;
            lookAtParams.curFrame = &curFrame;
            lookAtParams.prevFrame = &prevFrame;
            lookAtParams.curFrameWeight = curFrameWeight;
            lookAtParams.prevFrameWeight = prevFrameWeight;
            lookAtProcessor.process(lookAtParams);
            lookAtProcessor.upload(lookAtParams);
            uploadLookAts = true;
        }

        // Reset the max height tracking for all active framebuffers.
        fbManager.resetTracking();

        if ((overrideTarget != nullptr) && !usingMSAA) {
            targetManager.setOverride(overrideTargetKey, overrideTarget);
        }

        for (uint32_t w = 0; w < curFrame.workloads.size(); w++) {
            Workload &workload = workloads[curFrame.workloads[w]];

            // There's no guarantee the RSP was processed if framebuffers were not rendered.
            const bool processRSP = true;
            if (processRSP) {
                workload.resetRSPOutputBuffers();

                RSPProcessor::ProcessParams rspParams;
                rspParams.worker = ext.workloadGraphicsWorker;
                rspParams.drawData = &workload.drawData;
                rspParams.drawBuffers = &workload.drawBuffers;
                rspParams.outputBuffers = &workload.outputBuffers;
                rspParams.prevFrameWeight = prevFrameWeight;
                rspParams.curFrameWeight = curFrameWeight;
                rspProcessor->process(rspParams);
            }

            const bool processWorldVertices = prevFrame.matched;
            if (processWorldVertices) {
                workload.resetWorldOutputBuffers();

                VertexProcessor::ProcessParams vertexParams;
                vertexParams.worker = ext.workloadGraphicsWorker;
                vertexParams.drawData = &workload.drawData;
                vertexParams.drawBuffers = &workload.drawBuffers;
                vertexParams.outputBuffers = &workload.outputBuffers;
                vertexParams.curFrameWeight = curFrameWeight;
                vertexParams.prevFrameWeight = prevFrameWeight;
                vertexProcessor->process(vertexParams);
            }

            hlslpp::float2 fixedResScale;
            Framebuffer *colorFb;
            Framebuffer *depthFb;
            uint32_t nativeColorWidth;
            uint32_t nativeColorHeight;
            uint32_t targetWidth;
            uint32_t targetHeight;
            uint32_t targetMisalignX;
            uint32_t rtWidth;
            uint32_t rtHeight;
            RenderTarget *colorTarget;
            RenderTarget *depthTarget;
            RenderFramebufferKey fbKey;
#       if RT64_VR
            // An eye's own image and its depth: what covers the frame but for its rim covers the eye.
            auto opensRim = [&](const FramebufferPair &fbPair) {
                return (vrHost != nullptr) && (vrPass == VrPass::Eye) && (workload.viFbSize[1] > 0) &&
                    ((fbPair.colorImage.address == vrInfo.mainColorAddress) || fbPair.fastPaths.clearDepthOnly);
            };
#       endif
            auto getTargetsFromPair = [&](uint32_t f) {
                const FramebufferPair &fbPair = workload.fbPairs[f];
                const auto &colorImg = fbPair.colorImage;
                const auto &depthImg = fbPair.depthImage;
                fixedResScale = workloadConfig.resolutionScale;
                if (!fbPair.drawColorRect.isEmpty()) {
                    colorFb = nullptr;
                    depthFb = nullptr;
                    nativeColorWidth = colorImg.width;
                    nativeColorHeight = fbPair.drawColorRect.bottom(true);

                    // When the target is much bigger than the reference height, we reduce the resolution scaling (but clamped to 1.0).
                    const uint32_t heightThreshold = (workload.viFbSize[1] > 0) ? ((workload.viFbSize[1] * 3) / 2) : 360;
                    uint32_t downsampleMultiplier = workloadConfig.downsampleMultiplier;
                    if ((nativeColorHeight >= heightThreshold) && (fixedResScale[1] >= 2.0f)) {
                        fixedResScale = hlslpp::max(fixedResScale / 2.0f, hlslpp::float2(1.0f, 1.0f));
                        downsampleMultiplier = std::max(downsampleMultiplier / 2U, 1U);
                    }

                    if (fbPair.depthRead || fbPair.depthWrite || fbPair.fastPaths.clearDepthOnly) {
                        uint32_t depthAddress = fbPair.fastPaths.clearDepthOnly ? colorImg.address : depthImg.address;
                        depthFb = &fbManager.get(depthAddress, G_IM_SIZ_16b, nativeColorWidth, nativeColorHeight);
                        depthFb->everUsedAsDepth = true;
                    }
                    else {
                        depthFb = nullptr;
                    }

                    // Ensure dimensions are the same for the color and depth targets based on their previous sizes.
                    fbKey = RenderFramebufferKey();

                    if (!fbPair.fastPaths.clearDepthOnly) {
                        colorFb = &fbManager.get(colorImg.address, colorImg.siz, nativeColorWidth, nativeColorHeight);
                    }

                    if (colorFb != nullptr) {
                        fbKey.colorTargetKey = RenderTargetKey(colorFb->addressStart, colorFb->width, colorFb->siz, Framebuffer::Type::Color);
                        colorTarget = &targetManager.get(fbKey.colorTargetKey);
                    }
                    else {
                        colorTarget = nullptr;
                    }

                    // Apply the modifier key if we retrieved the override target.
                    if ((colorTarget != nullptr) && (colorTarget == overrideTarget)) {
                        fbKey.modifierKey = overrideTargetModifier;
                    }

                    fixedResScale = RenderTarget::computeFixedResolutionScale(colorImg.width, fixedResScale);
                    uint32_t frameHeight = nativeColorHeight;
#               if RT64_VR
                    // Rows that the game never draws are still the eye's.
                    if (opensRim(fbPair)) {
                        frameHeight = std::max(frameHeight, uint32_t(workload.viFbSize[1]));
                    }
#               endif
                    RenderTarget::computeScaledSize(nativeColorWidth, frameHeight, fixedResScale, targetWidth, targetHeight, targetMisalignX);

                    rtWidth = targetWidth;
                    rtHeight = targetHeight;

                    // The desired size should not be less than the existing size of the color and depth targets.
                    RenderTarget *chosenRt = nullptr;
                    if (depthFb != nullptr) {
                        fbKey.depthTargetKey = RenderTargetKey(depthFb->addressStart, depthFb->width, depthFb->siz, Framebuffer::Type::Depth);
                        depthTarget = &targetManager.get(fbKey.depthTargetKey);
#                   if RT64_VR
                        // The right eye has a depth image of its own: a game that draws a frame in several
                        // workloads tests against what the ones before it have left there.
                        if ((vrEye == 1) && !usingMSAA) {
                            std::unique_ptr<RenderTarget> &rightDepth = vrRightDepths[fbKey.depthTargetKey.hash()];
                            if (rightDepth == nullptr) {
                                rightDepth = std::make_unique<RenderTarget>(depthFb->addressStart, Framebuffer::Type::Depth, targetManager.multisampling, targetManager.usesHDR);
                            }

                            depthTarget = rightDepth.get();
                            fbKey.modifierKey |= 0x10000;
                        }
#                   endif
                        depthTarget->resolutionScale = fixedResScale;
                        rtWidth = std::max(rtWidth, depthTarget->width);
                        rtHeight = std::max(rtHeight, depthTarget->height);
                        chosenRt = depthTarget;
                    }
                    else {
                        depthTarget = nullptr;
                    }

                    if (colorTarget != nullptr) {
                        rtWidth = std::max(rtWidth, colorTarget->width);
                        rtHeight = std::max(rtHeight, colorTarget->height);
                        chosenRt = colorTarget;
                    }

                    assert(chosenRt != nullptr);
                    chosenRt->resolutionScale = fixedResScale;
                    chosenRt->downsampleMultiplier = downsampleMultiplier;
#               if RT64_VR
                    // The eye image is a stretched render of the whole frame: no hor+ alignment.
                    if ((vrHost != nullptr) && ((vrFrame.mode == VrFrame::Mode::Stereo) || (vrFrame.mode == VrFrame::Mode::Hud))) {
                        targetMisalignX = 0;
                    }
#               endif
                    chosenRt->misalignX = targetMisalignX;
                    chosenRt->invMisalignX = (targetMisalignX > 0) ? (std::lround(fixedResScale.y) - targetMisalignX) : 0;

                    assert((colorTarget != nullptr) || (depthTarget != nullptr));
                    return true;
                }
                else {
                    return false;
                }
            };

#       if RT64_VR
            bool vrBackdropInPass = (vrEye >= 0) && (vrBackdropPair >= 0) && workload.drawData.vrFarMapValid && !vrCallClass.empty() && !vrBackdropFailed;
            bool backdropCleared = false;
            bool eyeCleared = false;
            if (vrBackdropInPass && (vrBackdrop == nullptr)) {
                vrBackdrop = std::make_unique<VrBackdrop>();
                if (!vrBackdrop->setup(ext.device)) {
                    vrBackdrop.reset();
                    vrBackdropFailed = true;
                    vrBackdropInPass = false;
                }
            }

            const bool drawsBackdrop = vrBackdropInPass && !vrBackdropDrawn;
#       endif
            thread_local std::unordered_set<RenderTarget *> resizedTargets;
            thread_local std::vector<std::pair<RenderTarget *, RenderTarget *>> colorDepthPairs;
            resizedTargets.clear();
            colorDepthPairs.clear();

            const uint32_t fbPairCount = (debuggerRenderer.framebufferIndex >= 0) ? (debuggerRenderer.framebufferIndex + 1) : workload.fbPairCount;
            for (uint32_t f = 0; f < fbPairCount; f++) {
                const FramebufferPair &fbPair = workload.fbPairs[f];
#           if RT_ENABLED
                for (uint32_t p = 0; p < fbPair.projectionCount; p++) {
                    const Projection &proj = fbPair.projections[p];
                    const bool perspProj = (proj.type == Projection::Type::Perspective);
                    const bool rtProj = (perspProj && workloadConfig.raytracingEnabled && fbPair.depthWrite); // TODO: Move this condition out of here, ideally by moving the shader submission elsewhere.
                    if (!rtProj) {
                        continue;
                    }

                    // Submit RT shaders if it's an RT proj.
                    for (uint32_t d = 0; d < proj.gameCallCount; d++) {
                        const GameCall &call = proj.gameCalls[d];
                        ext.rtShaderCache->submit(call.shaderDesc);
                    }
                }
#           endif

                // Resize the render targets for this framebuffer pair if necessary.
                if (getTargetsFromPair(f)) {
                    // Resize the native target buffers.
                    if (colorFb != nullptr) {
                        colorFb->nativeTarget.resetBufferHistory();
                    }

                    if (depthFb != nullptr) {
                        depthFb->nativeTarget.resetBufferHistory();
                    }

                    if ((colorTarget != nullptr) && colorTarget->resize(ext.workloadGraphicsWorker, rtWidth, rtHeight)) {
                        resizedTargets.emplace(colorTarget);
                        colorFb->readHeight = 0;
                    }

#               if RT64_VR
                    // The backdrop's image, sized as the HUD's.
                    if (drawsBackdrop && (colorTarget != nullptr) && (fbPair.colorImage.address == vrInfo.mainColorAddress) && (int32_t(f) <= vrBackdropPair)) {
                        const uint32_t frameHeight = (workload.viFbSize[1] > 0) ? uint32_t(workload.viFbSize[1]) : nativeColorHeight;
                        vrHudScale = std::max((VrHudWidth + nativeColorWidth / 2) / nativeColorWidth, 1U);
                        const uint32_t width = nativeColorWidth * vrHudScale, height = std::max(frameHeight, nativeColorHeight) * vrHudScale;
                        if (vrBackdropTarget == nullptr) {
                            vrBackdropTarget = std::make_unique<RenderTarget>(0, Framebuffer::Type::Color, RenderMultisampling(), targetManager.usesHDR);
                            vrBackdropDepthTarget = std::make_unique<RenderTarget>(0, Framebuffer::Type::Depth, RenderMultisampling(), targetManager.usesHDR);
                        }

                        if (vrBackdropTarget->resize(ext.workloadGraphicsWorker, width, height)) {
                            resizedTargets.emplace(vrBackdropTarget.get());
                            vrBackdrop->invalidateSources();
                        }

                        if (vrBackdropDepthTarget->resize(ext.workloadGraphicsWorker, width, height)) {
                            resizedTargets.emplace(vrBackdropDepthTarget.get());
                        }
                    }

                    // The HUD images have a whole number of pixels for each of the game's, the same
                    // both ways: 2D that keeps the game's own pixels loses rows of its texture
                    // otherwise (RasterPS), as in an eye's size. With a depth target of their own.
                    if (vrHudInPass() && (colorTarget != nullptr) && (fbPair.colorImage.address == vrInfo.mainColorAddress)) {
                        const uint32_t frameHeight = (workload.viFbSize[1] > 0) ? uint32_t(workload.viFbSize[1]) : nativeColorHeight;
                        vrHudScale = std::max((VrHudWidth + nativeColorWidth / 2) / nativeColorWidth, 1U);
                        vrHudFrameWidth = nativeColorWidth * vrHudScale;
                        vrHudFrameHeight = frameHeight * vrHudScale;
                        const uint32_t hudWidth = vrHudFrameWidth, hudHeight = std::max(frameHeight, nativeColorHeight) * vrHudScale;
                        for (uint32_t h = 0; h < 2; h++) {
                            if (vrHudTarget[h]->resize(ext.workloadGraphicsWorker, hudWidth, hudHeight)) {
                                resizedTargets.emplace(vrHudTarget[h].get());
                            }
                        }

                        if (vrHudDepthTarget == nullptr) {
                            vrHudDepthTarget = std::make_unique<RenderTarget>(0, Framebuffer::Type::Depth, RenderMultisampling(), targetManager.usesHDR);
                            vrHudDepthTarget->setupDepth(ext.workloadGraphicsWorker, hudWidth, hudHeight);
                        }

                        if (vrHudDepthTarget->resize(ext.workloadGraphicsWorker, hudWidth, hudHeight)) {
                            resizedTargets.emplace(vrHudDepthTarget.get());
                        }
                    }
#               endif

                    // Set up the dummy target used for rendering the depth if no depth framebuffer is active.
                    if (depthFb == nullptr) {
                        if (dummyDepthTarget == nullptr) {
                            dummyDepthTarget = std::make_unique<RenderTarget>(0, Framebuffer::Type::Depth, targetManager.multisampling, targetManager.usesHDR);
                            dummyDepthTarget->setupDepth(ext.workloadGraphicsWorker, rtWidth, rtHeight);
                        }

                        if ((dummyDepthTarget != nullptr) && dummyDepthTarget->resize(ext.workloadGraphicsWorker, rtWidth, rtHeight)) {
                            resizedTargets.emplace(dummyDepthTarget.get());
                        }

                        if (colorTarget != nullptr) {
                            colorDepthPairs.emplace_back(colorTarget, dummyDepthTarget.get());
                        }
                    }
                    else if (depthTarget != nullptr) {
                        if (colorTarget != nullptr) {
                            colorDepthPairs.emplace_back(colorTarget, depthTarget);
                        }

                        if (depthTarget->resize(ext.workloadGraphicsWorker, rtWidth, rtHeight)) {
                            resizedTargets.emplace(depthTarget);
                            depthFb->readHeight = 0;
                        }
                    }
                }

                fbManager.setupOperations(ext.workloadGraphicsWorker, fbPair.startFbOperations, fixedResScale, targetManager, &resizedTargets);
                fbManager.setupOperations(ext.workloadGraphicsWorker, fbPair.endFbOperations, fixedResScale, targetManager, &resizedTargets);
            }

            // Make sure all depth targets are at least bigger than their corresponding color targets.
            for (auto colorDepthPair : colorDepthPairs) {
                if (colorDepthPair.second->resize(ext.workloadGraphicsWorker, colorDepthPair.first->width, colorDepthPair.first->height)) {
                    resizedTargets.emplace(colorDepthPair.second);
                }
            }

            for (RenderTarget *renderTarget : resizedTargets) {
                renderFramebufferManager->destroyAllWithRenderTarget(renderTarget);
            }

            uint32_t gameCallCursor = 0;
            const uint32_t gameCallCountMax = (debuggerRenderer.globalDrawCallIndex >= 0) ? (debuggerRenderer.globalDrawCallIndex + 1) : workload.gameCallCount;
            thread_local std::vector<BufferUploader *> bufferUploaders;
            bufferUploaders.clear();
#       if RT64_VR
            if (vrActiveSlot != nullptr) {
                bufferUploaders.emplace_back(vrDrawUploader.get());
            }
#       endif

            // Indicate to the texture cache the textures must not be deleted.
            ext.textureCache->incrementLock();

            // Reset the texture cache vectors for the framebuffer renderer.
            framebufferRenderer->updateTextureCache(ext.textureCache);

            for (uint32_t f = 0; f < fbPairCount; f++) {
                const FramebufferPair &fbPair = workload.fbPairs[f];
                fbManager.performDiscards(fbPair.startFbDiscards);
            }
            
            // Add all framebuffer pairs to the framebuffer renderer and setup the operations.
            scratchFbChangePool.reset();
            fbManager.resetOperations();
            framebufferRenderer->resetFramebuffers(ext.workloadGraphicsWorker, ubershadersVisible, workload.extended.ditherNoiseStrength, targetManager.multisampling);

#       if RT_ENABLED
            if (workloadConfig.raytracingEnabled) {
                framebufferRenderer->resetRaytracing(ext.rtShaderCache, ext.blueNoiseTexture);
            }
#       endif

            for (uint32_t f = 0; f < fbPairCount; f++) {
                const FramebufferPair &fbPair = workload.fbPairs[f];
                if (getTargetsFromPair(f)) {
                    RenderFramebufferStorage &fbStorage = renderFramebufferManager->get(fbKey, colorTarget, (depthTarget != nullptr) ? depthTarget : dummyDepthTarget.get());
                    FramebufferRenderer::DrawParams drawParams;
                    drawParams.worker = ext.workloadGraphicsWorker;
                    drawParams.fbStorage = &fbStorage;
                    drawParams.curWorkload = &workload;
                    drawParams.fbPairIndex = f;
                    drawParams.fbWidth = nativeColorWidth;
                    drawParams.fbHeight = nativeColorHeight;
                    drawParams.targetWidth = targetWidth;
                    drawParams.targetHeight = targetHeight;
                    drawParams.rasterShaderCache = ext.rasterShaderCache;
                    drawParams.resolutionScale = fixedResScale;
                    drawParams.aspectRatioSource = workloadConfig.aspectRatioSource;
                    drawParams.aspectRatioTarget = workloadConfig.aspectRatioTarget;
                    drawParams.extAspectPercentage = workloadConfig.extAspectPercentage;
                    drawParams.horizontalMisalignment = (colorTarget != nullptr) ? float(colorTarget->misalignX) : float(depthTarget->misalignX);
                    drawParams.presetScene = curFrame.presetScene;
                    drawParams.rtEnabled = workloadConfig.raytracingEnabled;
                    drawParams.submissionFrame = workload.submissionFrame;
                    drawParams.deltaTimeMs = deltaTimeMs;
                    drawParams.ubershadersOnly = ubershadersOnly;
                    drawParams.postBlendNoise = workloadConfig.postBlendNoise;
                    drawParams.postBlendNoiseNegative = workloadConfig.postBlendNoiseNegative;
                    drawParams.maxGameCall = std::min(gameCallCountMax - gameCallCursor, fbPair.gameCallCount);
#               if RT64_VR
                    // Eye passes stretch the frame to the eye (aspect correction off).
                    drawParams.vrStretched = (vrEye >= 0) || vrHudOnlyPass;
                    drawParams.vrEyePass = (vrEye >= 0);
                    drawParams.vrOpenFrame = opensRim(fbPair) ? workload.drawData.vrFrame : FixedRect();

                    // Eye passes leave the HUD out; HUD passes draw only the HUD (rt64_vr.h).
                    if ((vrHost != nullptr) && (vrPass != VrPass::None) && !vrCallClass.empty()) {
                        drawParams.vrCallClass = vrCallClass.data();
                        drawParams.vrCallClassCount = uint32_t(vrCallClass.size());
                        drawParams.vrSkipMask = (1U << VrCallHud) | (1U << VrCallBlanking);
                    }

                    // The backdrop is drawn behind everything when its image is complete.
                    if (vrBackdropInPass && (fbPair.colorImage.address == vrInfo.mainColorAddress) && (colorTarget != nullptr)) {
                        drawParams.vrCallClass = vrCallClass.data();
                        drawParams.vrCallClassCount = uint32_t(vrCallClass.size());
                        drawParams.vrSkipMask |= (1U << VrCallBackdrop);
                        if (drawsBackdrop && (int32_t(f) <= vrBackdropPair)) {
                            RenderFramebufferKey backdropKey;
                            backdropKey.colorTargetKey = RenderTargetKey(0x7E60, vrBackdropTarget->width, G_IM_SIZ_32b, Framebuffer::Type::Color);
                            backdropKey.depthTargetKey = RenderTargetKey(0x7E70, vrBackdropDepthTarget->width, G_IM_SIZ_16b, Framebuffer::Type::Depth);
                            backdropKey.modifierKey = 0x7E6;
                            FramebufferRenderer::DrawParams backdropParams = drawParams;
                            backdropParams.vrEyePass = false;
                            backdropParams.vrOpenFrame = FixedRect();
                            backdropParams.fbStorage = &renderFramebufferManager->get(backdropKey, vrBackdropTarget.get(), vrBackdropDepthTarget.get());
                            backdropParams.resolutionScale = float(vrHudScale);
                            backdropParams.targetWidth = vrBackdropTarget->width;
                            backdropParams.targetHeight = vrBackdropTarget->height;
                            backdropParams.horizontalMisalignment = 0.0f;
                            backdropParams.vrSkipMask = uint8_t(~(1U << VrCallBackdrop));
                            framebufferRenderer->addFramebuffer(backdropParams);
                        }
                    }
#               endif
                    framebufferRenderer->addFramebuffer(drawParams);
#               if RT64_VR
                    // The HUD's calls again, into the black and the white HUD images.
                    if (vrHudInPass() && (fbPair.colorImage.address == vrInfo.mainColorAddress) && (colorTarget != nullptr)) {
                        for (uint32_t h = 0; h < 2; h++) {
                            RenderFramebufferKey hudKey;
                            hudKey.colorTargetKey = RenderTargetKey(0x7E20 + h, vrHudTarget[h]->width, G_IM_SIZ_32b, Framebuffer::Type::Color);
                            hudKey.depthTargetKey = RenderTargetKey(0x7E30, vrHudDepthTarget->width, G_IM_SIZ_16b, Framebuffer::Type::Depth);
                            hudKey.modifierKey = 0x7E2 + h;
                            RenderFramebufferStorage &hudStorage = renderFramebufferManager->get(hudKey, vrHudTarget[h].get(), vrHudDepthTarget.get());
                            FramebufferRenderer::DrawParams hudParams = drawParams;
                            hudParams.vrEyePass = false;
                            hudParams.vrOpenFrame = FixedRect();
                            hudParams.fbStorage = &hudStorage;
                            hudParams.resolutionScale = float(vrHudScale);
                            hudParams.targetWidth = vrHudTarget[h]->width;
                            hudParams.targetHeight = vrHudTarget[h]->height;
                            hudParams.horizontalMisalignment = 0.0f;
                            hudParams.vrSkipMask = uint8_t(~(1U << VrCallHud));
                            framebufferRenderer->addFramebuffer(hudParams);
                        }
                    }
#               endif
                }
                
                gameCallCursor += fbPair.gameCallCount;
            }

            // Create all GPU tile mappings and upload them.
            if (!workload.drawData.gpuTiles.empty()) {
                std::pair<size_t, size_t> gpuTileRange;
                gpuTileRange.first = 0;
                gpuTileRange.second = workload.drawData.gpuTiles.size();
                framebufferRenderer->createGPUTiles(workload.drawData.callTiles.data(), uint32_t(workload.drawData.gpuTiles.size()),
                    workload.drawData.gpuTiles.data(), &fbManager, ext.textureCache, workload.submissionFrame);

                // Upload the GPU tiles.
                ext.workloadTilesUploader->submit(ext.workloadGraphicsWorker, {
                    { workload.drawData.gpuTiles.data(), gpuTileRange, sizeof(interop::GPUTile), RenderBufferFlag::STORAGE, { }, &workload.drawBuffers.gpuTilesBuffer}
                });

                bufferUploaders.emplace_back(ext.workloadTilesUploader);
            }

            if (uploadVelocity) {
                bufferUploaders.emplace_back(ext.workloadVelocityUploader);
                uploadVelocity = false;
            }

            if (uploadExtras) {
                bufferUploaders.emplace_back(ext.workloadExtrasUploader);
                uploadExtras = false;
            }

            if (uploadProjections) {
                bufferUploaders.emplace_back(projectionProcessor.bufferUploader.get());
                uploadProjections = false;
            }

            if (uploadTransforms) {
                bufferUploaders.emplace_back(transformProcessor.bufferUploader.get());
                uploadTransforms = false;
            }

            if (uploadTiles) {
                bufferUploaders.emplace_back(tileProcessor.bufferUploader.get());
                uploadTiles = false;
            }

            if (uploadLookAts) {
                bufferUploaders.emplace_back(lookAtProcessor.bufferUploader.get());
                uploadLookAts = false;
            }

#       if RT_ENABLED
            if (workloadConfig.raytracingEnabled) {
                ext.rtShaderCache->setNextState();
            }
#       endif

            workerMutex.lock();
            ext.workloadGraphicsWorker->commandList->begin();
#       if RT64_VR
            ext.workloadGraphicsWorker->commandList->resetQueryPool(queryPool.get(), 0, 3);
            VrPassMarks &passMarks = GetVrPassMarks();
            passMarks.count = 0;
            passMarks.pool = nullptr;
            const bool passTimes = (vrPassMarkPool != nullptr) && (vrEye >= 0) && ((vrPassMarkFrames++ % 1200) < 2);
            if (passTimes) {
                ext.workloadGraphicsWorker->commandList->resetQueryPool(vrPassMarkPool.get(), 0, 128);
                passMarks.pool = vrPassMarkPool.get();
                passMarks.capacity = 128;
                VrPassMark(ext.workloadGraphicsWorker->commandList.get(), 0);
            }
#       else
            ext.workloadGraphicsWorker->commandList->resetQueryPool(queryPool.get(), 0, 2);
#       endif
            ext.workloadGraphicsWorker->commandList->writeTimestamp(queryPool.get(), 0);
            framebufferRenderer->endFramebuffers(ext.workloadGraphicsWorker, &workload.drawBuffers, &workload.outputBuffers, workloadConfig.raytracingEnabled);
            framebufferRenderer->recordSetup(ext.workloadGraphicsWorker, bufferUploaders, processRSP ? rspProcessor.get() : nullptr, processWorldVertices ? vertexProcessor.get() : nullptr, &workload.outputBuffers, workloadConfig.raytracingEnabled);
            
            // Record all framebuffer pairs.
            uint32_t framebufferIndex = 0;
#       if RT64_VR
            bool startColor = (vrEye >= 0) && (vrPass == VrPass::Eye) && (vrStartColor != 0);
            bool startDepth = (vrEye >= 0) && (vrStartDepth != 0);
#       endif
            for (uint32_t f = 0; f < fbPairCount; f++) {
                const FramebufferPair &fbPair = workload.fbPairs[f];
                bool validTargets = getTargetsFromPair(f);
                fbManager.recordOperations(ext.workloadGraphicsWorker, &workload.fbChangePool, &workload.fbStorage, ext.shaderLibrary, ext.textureCache,
                    fbPair.startFbOperations, targetManager, fixedResScale, f, workload.submissionFrame);

                if (validTargets) {
                    const auto &colorImg = fbPair.colorImage;
                    const auto &depthImg = fbPair.depthImage;
                    bool colorFormatUpdated = false;
#               if RT64_VR
                    if (startColor && (colorFb != nullptr) && (colorImg.address == vrStartColor)) {
                        colorTarget->clearColorTarget(ext.workloadGraphicsWorker);
                        colorFb->discardLastWrite();
                        startColor = false;
                    }

                    if (startDepth && (colorFb != nullptr) && (depthFb != nullptr) && (depthImg.address == vrStartDepth)) {
                        depthTarget->clearDepthTarget(ext.workloadGraphicsWorker);
                        depthFb->discardLastWrite();
                        startDepth = false;
                    }
#               endif
                    if (colorFb != nullptr) {
                        if (colorImg.formatChanged) {
                            colorFb->discardLastWrite();
                        }
                        else if (colorFb->isLastWriteDifferent(Framebuffer::Type::Color)) {
                            RenderTargetKey otherColorTargetKey(colorFb->addressStart, colorFb->width, colorFb->siz, colorFb->lastWriteType);
                            RenderTarget &otherColorTarget = targetManager.get(otherColorTargetKey);
                            if (!otherColorTarget.isEmpty()) {
                                const FixedRect &r = colorFb->lastWriteRect;
                                colorTarget->copyFromTarget(ext.workloadGraphicsWorker, &otherColorTarget, r.left(false), r.top(false), r.width(false, true), r.height(false, true), ext.shaderLibrary);
                                colorFb->discardLastWrite();
                                colorFormatUpdated = true;
                            }
                        }

                        if (colorImg.formatChanged) {
                            colorTarget->clearColorTarget(ext.workloadGraphicsWorker);
                            colorFb->readHeight = 0;
                        }

                        if (colorFb->height > colorFb->readHeight) {
                            uint32_t readRowCount = colorFb->height - colorFb->readHeight;
                            FramebufferChange *colorFbChange = colorFb->readChangeFromStorage(ext.workloadGraphicsWorker, workload.fbStorage, scratchFbChangePool,
                                Framebuffer::Type::Color, colorImg.fmt, f, colorFb->readHeight, readRowCount, ext.shaderLibrary);

                            if (colorFbChange != nullptr) {
                                colorTarget->copyFromChanges(ext.workloadGraphicsWorker, *colorFbChange, colorFb->width, readRowCount, colorFb->readHeight, ext.shaderLibrary);
                            }

                            colorFb->readHeight = colorFb->height;
                        }
                    }

                    bool depthFormatUpdated = false;
                    bool depthFbChanged = false;
                    bool depthFbTypeChanged = false;
                    if (depthFb != nullptr) {
                        depthFbTypeChanged = (depthFb->lastWriteType == Framebuffer::Type::Color);

                        bool imgFormatChanged = (colorFb == nullptr) ? colorImg.formatChanged : depthImg.formatChanged;
                        if (imgFormatChanged) {
                            depthFb->discardLastWrite();
                        }
                        else if (depthFb->isLastWriteDifferent(Framebuffer::Type::Depth)) {
                            RenderTargetKey otherDepthTargetKey(depthFb->addressStart, depthFb->width, depthFb->siz, depthFb->lastWriteType);
                            RenderTarget &otherDepthTarget = targetManager.get(otherDepthTargetKey);
                            if (!otherDepthTarget.isEmpty()) {
                                const FixedRect &r = depthFb->lastWriteRect;
                                depthTarget->copyFromTarget(ext.workloadGraphicsWorker, &otherDepthTarget, r.left(false), r.top(false), r.width(false, true), r.height(false, true), ext.shaderLibrary);
                                depthFb->discardLastWrite();
                                depthFormatUpdated = true;
                            }
                        }

                        if (imgFormatChanged) {
                            depthTarget->clearDepthTarget(ext.workloadGraphicsWorker);
                            depthFb->readHeight = 0;
                        }

                        if (depthFb->height > depthFb->readHeight) {
                            uint32_t readRowCount = depthFb->height - depthFb->readHeight;
                            FramebufferChange *depthFbChange = depthFb->readChangeFromStorage(ext.workloadGraphicsWorker, workload.fbStorage, scratchFbChangePool, Framebuffer::Type::Depth,
                                G_IM_FMT_DEPTH, f, depthFb->readHeight, readRowCount, ext.shaderLibrary);

                            if (depthFbChange != nullptr) {
                                depthTarget->copyFromChanges(ext.workloadGraphicsWorker, *depthFbChange, depthFb->width, readRowCount, depthFb->readHeight, ext.shaderLibrary);
                                depthFbChanged = true;
                            }

                            depthFb->readHeight = depthFb->height;
                        }
                    }
                    
#               if RT64_VR
                    // Games that draw over the whole frame don't clear it. An eye sees past what they
                    // draw, where an older picture would show.
                    if (!eyeCleared && (colorTarget != nullptr) && opensRim(fbPair) && !fbPair.fastPaths.clearDepthOnly) {
                        eyeCleared = true;
                        FixedRect drawn;
                        for (uint32_t m = 0; m < workload.fbPairCount; m++) {
                            if ((workload.fbPairs[m].colorImage.address == fbPair.colorImage.address) && !workload.fbPairs[m].drawColorRect.isNull()) {
                                drawn.merge(workload.fbPairs[m].drawColorRect);
                            }
                        }

                        // Unless the CPU has drawn a part of this one.
                        if (ProjectionProcessor::vrFillsFrame(drawn, workload.drawData.vrFrame) || fbPair.startFbOperations.empty()) {
                            colorTarget->clearColorTarget(ext.workloadGraphicsWorker);
                            ext.workloadGraphicsWorker->commandList->setFramebuffer(nullptr);
                        }
                    }

                    // An eye's picture reaches into the rim, where a flat one that follows it in the
                    // same image draws nothing.
                    if (colorTarget != nullptr) {
                        if (opensRim(fbPair) && (colorTarget != overrideTarget)) {
                            vrOpenedTargets.insert(colorTarget);
                        }
                        else if ((vrPass != VrPass::Eye) && (vrOpenedTargets.erase(colorTarget) > 0) && !fbPair.scissorRect.isNull()) {
                            const FixedRect &r = fbPair.scissorRect;
                            const int32_t width = int32_t(colorTarget->width), height = int32_t(colorTarget->height);
                            const int32_t left = std::clamp(int32_t(r.left(false) * fixedResScale.x), 0, width), right = std::clamp(int32_t(r.right(true) * fixedResScale.x), left, width);
                            const int32_t top = std::clamp(int32_t(r.top(false) * fixedResScale.y), 0, height), bottom = std::clamp(int32_t(r.bottom(true) * fixedResScale.y), top, height);
                            const RenderRect strips[] = { RenderRect(0, 0, width, top), RenderRect(0, bottom, width, height), RenderRect(0, top, left, bottom), RenderRect(right, top, width, bottom) };
                            std::vector<RenderRect> rim;
                            for (const RenderRect &strip : strips) {
                                if (!strip.isEmpty()) {
                                    rim.emplace_back(strip);
                                }
                            }

                            if (!rim.empty() && ProjectionProcessor::vrFillsFrame(r, FixedRect(0, 0, int32_t(nativeColorWidth) * 4, int32_t(nativeColorHeight) * 4))) {
                                colorTarget->setupColorFramebuffer(ext.workloadGraphicsWorker);
                                ext.workloadGraphicsWorker->commandList->barriers(RenderBarrierStage::GRAPHICS, RenderTextureBarrier(colorTarget->texture.get(), RenderTextureLayout::COLOR_WRITE));
                                ext.workloadGraphicsWorker->commandList->setFramebuffer(colorTarget->textureFramebuffer.get());
                                ext.workloadGraphicsWorker->commandList->clearColor(0, RenderColor(0.0f, 0.0f, 0.0f, 1.0f), rim.data(), uint32_t(rim.size()));
                                ext.workloadGraphicsWorker->commandList->setFramebuffer(nullptr);
                            }
                        }
                    }

                    if (vrBackdropInPass && (fbPair.colorImage.address == vrInfo.mainColorAddress) && (colorTarget != nullptr)) {
                        RenderCommandList *commandList = ext.workloadGraphicsWorker->commandList.get();
                        if (drawsBackdrop && (int32_t(f) <= vrBackdropPair)) {
                            vrBackdropDrawn = true;
                            if (!backdropCleared) {
                                backdropCleared = true;
                                vrBackdropDepthTarget->clearDepthTarget(ext.workloadGraphicsWorker);
                                vrBackdropTarget->setupColorFramebuffer(ext.workloadGraphicsWorker);
                                commandList->barriers(RenderBarrierStage::GRAPHICS, RenderTextureBarrier(vrBackdropTarget->texture.get(), RenderTextureLayout::COLOR_WRITE));
                                commandList->setFramebuffer(vrBackdropTarget->textureFramebuffer.get());
                                commandList->clearColor(0, RenderColor(0.0f, 0.0f, 0.0f, 1.0f));
                            }

                            framebufferRenderer->recordFramebuffer(ext.workloadGraphicsWorker, framebufferIndex++);
                        }

                        const RenderFramebufferStorage *storage = framebufferRenderer->framebufferVector[framebufferIndex].renderTargetDrawCall.fbStorage;
                        RenderTarget *depth = (depthTarget != nullptr) ? depthTarget : dummyDepthTarget.get();
                        if ((int32_t(f) == vrBackdropPair) && (storage != nullptr) && (storage->colorDepthWrite != nullptr) && (depth != nullptr)) {
                            const RenderTextureBarrier barriers[] = {
                                RenderTextureBarrier(vrBackdropTarget->texture.get(), RenderTextureLayout::SHADER_READ),
                                RenderTextureBarrier(colorTarget->texture.get(), RenderTextureLayout::COLOR_WRITE),
                                RenderTextureBarrier(depth->texture.get(), RenderTextureLayout::DEPTH_WRITE)
                            };
                            commandList->barriers(RenderBarrierStage::GRAPHICS, barriers, uint32_t(std::size(barriers)));

                            const float frameWidth = float(nativeColorWidth * vrHudScale);
                            const float gameHeight = (workload.viFbSize[1] > 0) ? float(workload.viFbSize[1]) : float(nativeColorHeight);
                            const float frameHeight = gameHeight * float(vrHudScale);
                            VrBackdrop::Constants constants;
                            memcpy(constants.rows, workload.drawData.vrFarMap, sizeof(constants.rows));
                            memcpy(constants.lens, workload.drawData.vrFarLens, sizeof(constants.lens));
                            // From the middle of the picture's second pixel on: the outer ones can be
                            // half drawn, and they would go on as a dark band.
                            const float inset = 1.5f * float(vrHudScale);
                            constants.clampRect[0] = vrBackdropRect[0] * frameWidth + inset;
                            constants.clampRect[1] = vrBackdropRect[1] * frameHeight + inset;
                            constants.clampRect[2] = vrBackdropRect[2] * frameWidth - inset;
                            constants.clampRect[3] = vrBackdropRect[3] * frameHeight - inset;
                            constants.size[0] = float(targetWidth);
                            constants.size[1] = gameHeight * float(fixedResScale.y);
                            constants.size[2] = frameWidth;
                            constants.size[3] = frameHeight;
                            // A camera with bars above and below keeps them.
                            const FixedRect &w = vrBackdropWindow;
                            const RenderRect window = w.isNull() ? RenderRect(0, 0, int32_t(targetWidth), int32_t(targetHeight)) :
                                RenderRect(std::max(int32_t(w.left(false) * fixedResScale.x), 0), std::max(int32_t(w.top(false) * fixedResScale.y), 0),
                                    std::min(int32_t(w.right(true) * fixedResScale.x), int32_t(targetWidth)), std::min(int32_t(w.bottom(true) * fixedResScale.y), int32_t(targetHeight)));
                            vrBackdrop->record(commandList, uint32_t(vrEye), vrBackdropTarget->texture.get(), storage->colorDepthWrite.get(), constants, targetWidth, targetHeight, window);
                        }
                    }

                    // The hidden-area mask, once an eye pass, before the eye image's first pair.
                    if ((vrEye >= 0) && !vrMaskDrawn && (fbPair.colorImage.address == vrInfo.mainColorAddress) && (colorTarget != nullptr) && (depthTarget != nullptr)) {
                        vrMaskDrawn = true;
                        const float *maskXY = nullptr;
                        const uint32_t maskVertices = vrHost->hiddenMesh(uint32_t(vrEye), &maskXY);
                        if ((maskVertices >= 3) && (vrHiddenMask == nullptr) && !vrHiddenMaskFailed) {
                            vrHiddenMask = std::make_unique<VrHiddenMask>();
                            if (!vrHiddenMask->setup(ext.device)) {
                                vrHiddenMask.reset();
                                vrHiddenMaskFailed = true;
                            }
                        }

                        const RenderFramebufferStorage *maskStorage = framebufferRenderer->framebufferVector[framebufferIndex].renderTargetDrawCall.fbStorage;
                        if ((maskVertices >= 3) && (vrHiddenMask != nullptr) && (maskStorage != nullptr) && (maskStorage->colorDepthWrite != nullptr)) {
                            const RenderTextureBarrier maskBarriers[] = {
                                RenderTextureBarrier(colorTarget->texture.get(), RenderTextureLayout::COLOR_WRITE),
                                RenderTextureBarrier(depthTarget->texture.get(), RenderTextureLayout::DEPTH_WRITE)
                            };
                            ext.workloadGraphicsWorker->commandList->barriers(RenderBarrierStage::GRAPHICS, maskBarriers, uint32_t(std::size(maskBarriers)));
                            vrHiddenMask->record(ext.workloadGraphicsWorker->commandList.get(), uint32_t(vrEye), maskXY, maskVertices, maskStorage->colorDepthWrite.get(),
                                targetWidth, targetHeight);
                        }
                    }
                    // Only the main eye raster; framebuffer operations and the HUD entries
                    // below keep ordinary framebuffers even when they share this submission.
                    const bool foveateEye = vrHost && vrEye >= 0 && (fbPair.colorImage.address == vrInfo.mainColorAddress);
                    framebufferRenderer->setVrFoveation(foveateEye ? vrHost : nullptr, vrEye);
#               endif
                    framebufferRenderer->recordFramebuffer(ext.workloadGraphicsWorker, framebufferIndex++);
#if RT64_VR
                    framebufferRenderer->setVrFoveation(nullptr, -1);
#endif
#               if RT64_VR
                    // The HUD entries added after this pair: from plain black and white images.
                    if (vrHudInPass() && (fbPair.colorImage.address == vrInfo.mainColorAddress) && (colorTarget != nullptr)) {
                        for (uint32_t h = 0; h < 2; h++) {
                            RenderTarget *hudTarget = vrHudTarget[h].get();
                            if (!vrHudCleared && (h == 0)) {
                                vrHudDepthTarget->clearDepthTarget(ext.workloadGraphicsWorker);
                            }

                            if (!vrHudCleared) {
                                const float v = (h == 1) ? 1.0f : 0.0f;
                                hudTarget->setupColorFramebuffer(ext.workloadGraphicsWorker);
                                ext.workloadGraphicsWorker->commandList->barriers(RenderBarrierStage::GRAPHICS, RenderTextureBarrier(hudTarget->texture.get(), RenderTextureLayout::COLOR_WRITE));
                                ext.workloadGraphicsWorker->commandList->setFramebuffer(hudTarget->textureFramebuffer.get());
                                ext.workloadGraphicsWorker->commandList->clearColor(0, RenderColor(v, v, v, 1.0f));
                            }

                            framebufferRenderer->recordFramebuffer(ext.workloadGraphicsWorker, framebufferIndex++);
                        }

                        vrHudCleared = true;
                    }
#               endif

                    // Transition the render targets in case the present queue will show them so it doesn't have to perform transitions.
                    if (colorTarget != nullptr && depthTarget != nullptr) {
                        RenderTextureBarrier textureBarriers[] = {
                            RenderTextureBarrier(colorTarget->texture.get(), RenderTextureLayout::SHADER_READ),
                            RenderTextureBarrier(depthTarget->texture.get(), RenderTextureLayout::SHADER_READ)
                        };

                        ext.workloadGraphicsWorker->commandList->barriers(RenderBarrierStage::GRAPHICS, textureBarriers, uint32_t(std::size(textureBarriers)));
                    }
                    else {
                        RenderTarget *chosenTarget = (colorTarget != nullptr) ? colorTarget : depthTarget;
                        ext.workloadGraphicsWorker->commandList->barriers(RenderBarrierStage::GRAPHICS, RenderTextureBarrier(chosenTarget->texture.get(), RenderTextureLayout::SHADER_READ));
                    }

                    // Do the resolve if using MSAA while target override is active and we're on the correct framebuffer pair index.
                    if (usingMSAA && (overrideTarget != nullptr) && ((uint32_t)overrideTargetFbPairIndex == f)) {
                        overrideTarget->resize(ext.workloadGraphicsWorker, colorTarget->width, colorTarget->height);
                        overrideTarget->resolveFromTarget(ext.workloadGraphicsWorker, colorTarget, ext.shaderLibrary);
                    }

                    const uint64_t writeTimestamp = fbManager.nextWriteTimestamp();
                    FixedRect depthFbRect;
                    if (colorFb != nullptr) {
                        colorFb->lastWriteRect.merge(fbPair.drawColorRect.scaled(fixedResScale.x, fixedResScale.y));
                        colorFb->lastWriteType = Framebuffer::Type::Color;
                        colorFb->lastWriteFmt = colorImg.fmt;
                        colorFb->lastWriteTimestamp = writeTimestamp;
                        depthFbRect = fbPair.drawDepthRect;
                    }
                    else {
                        depthFbRect = fbPair.drawColorRect;
                    }
                    
                    const bool depthWrite = ((colorFb == nullptr) || depthFbChanged || depthFbTypeChanged || fbPair.depthWrite) && (depthFb != nullptr);
                    if (depthWrite && !depthFbRect.isNull()) {
                        depthFb->lastWriteRect.merge(depthFbRect.scaled(fixedResScale.x, fixedResScale.y));
                        depthFb->lastWriteType = Framebuffer::Type::Depth;
                        depthFb->lastWriteFmt = G_IM_FMT_DEPTH;
                        depthFb->lastWriteTimestamp = writeTimestamp;
                    }
                }
                
                fbManager.recordOperations(ext.workloadGraphicsWorker, &workload.fbChangePool, &workload.fbStorage, ext.shaderLibrary, ext.textureCache,
                    fbPair.endFbOperations, targetManager, fixedResScale, f, workload.submissionFrame);
            }

            ext.workloadGraphicsWorker->commandList->writeTimestamp(queryPool.get(), 1);
#       if RT64_VR
            VrPassMark(ext.workloadGraphicsWorker->commandList.get(), 0x400);
            // Eye pass: copy the finished main color image to the eye's output in this submission.
            if ((vrHost != nullptr) && (vrPass == VrPass::Eye) && (vrEye >= 0) && !overrideTargetKey.isEmpty()) {
                RenderTarget &eyeTarget = targetManager.get(overrideTargetKey);
                if (eyeTarget.texture != nullptr) {
                    // A draw into the host's image where it offers one (RT64_VR_EYE_COPY=transfer
                    // keeps the transfer copy, for comparisons).
                    static const bool transferCopy = (getenv("RT64_VR_EYE_COPY") != nullptr) && (strcmp(getenv("RT64_VR_EYE_COPY"), "transfer") == 0);
                    if (!transferCopy && (vrEyeCopier == nullptr) && !vrEyeCopierFailed) {
                        vrEyeCopier = std::make_unique<VrEyeCopier>();
                        if (!vrEyeCopier->setup(ext.device)) {
                            vrEyeCopier.reset();
                            vrEyeCopierFailed = true;
                        }
                    }

                    uint32_t eyeFbWidth = 0, eyeFbHeight = 0;
                    RenderFramebuffer *eyeFramebuffer = (vrEyeCopier != nullptr) ? vrHost->eyeFramebuffer(uint32_t(vrEye), &eyeFbWidth, &eyeFbHeight) : nullptr;
                    if (eyeFramebuffer != nullptr) {
                        vrHost->beginEye(uint32_t(vrEye), ext.workloadGraphicsWorker->commandList.get());
                        VrEyeOverlay eyeOverlay;
                        const bool overlaid = vrHost->eyeOverlay(uint32_t(vrEye), eyeOverlay);
                        vrEyeCopier->record(ext.workloadGraphicsWorker->commandList.get(), uint32_t(vrEye), eyeTarget.texture.get(), eyeFramebuffer,
                            std::min(eyeFbWidth, vrFrame.eyeWidth), std::min(eyeFbHeight, vrFrame.eyeHeight), overlaid ? &eyeOverlay : nullptr);
                    }

                    vrHost->recordEye(uint32_t(vrEye), ext.workloadGraphicsWorker->commandList.get(), eyeTarget.texture.get(), vrFrame.eyeWidth, vrFrame.eyeHeight, eyeFramebuffer != nullptr);
                }
            }

            // HUD: after the white pass, solve both renders into the host's HUD image.
            if (vrHudInPass() && vrHudCleared && (vrHudTarget[0]->texture != nullptr) && (vrHudTarget[1]->texture != nullptr)) {
                RenderTexture *black = vrHudTarget[0]->texture.get();
                RenderTexture *white = vrHudTarget[1]->texture.get();
                const RenderTextureBarrier reads[] = {
                    RenderTextureBarrier(black, RenderTextureLayout::SHADER_READ),
                    RenderTextureBarrier(white, RenderTextureLayout::SHADER_READ)
                };
                ext.workloadGraphicsWorker->commandList->barriers(RenderBarrierStage::GRAPHICS, reads, uint32_t(std::size(reads)));
                vrHost->beginHud(ext.workloadGraphicsWorker->commandList.get());
                vrHudSolver->record(ext.workloadGraphicsWorker->commandList.get(), black, white, vrHudFrameWidth, vrHudFrameHeight,
                    vrHudFramebuffer, vrHudWidth, vrHudHeight);
                vrHost->endHud(ext.workloadGraphicsWorker->commandList.get());
                if (vrActiveSlot != nullptr) {
                    vrHost->recordHud(ext.workloadGraphicsWorker->commandList.get());
                }
            }
            VrPassMark(ext.workloadGraphicsWorker->commandList.get(), 0x500);
            ext.workloadGraphicsWorker->commandList->writeTimestamp(queryPool.get(), 2);
            if (passMarks.pool != nullptr) {
                // Every query must be written for the pool's results to be read.
                for (uint32_t m = passMarks.count; m < passMarks.capacity; m++) {
                    ext.workloadGraphicsWorker->commandList->writeTimestamp(passMarks.pool, m);
                }
            }

            passMarks.pool = nullptr;
#       endif
            ext.workloadGraphicsWorker->commandList->end();
            framebufferRenderer->waitForUploaders();
#       if RT64_VR
            vrLastEyeStats.recordMs = vrRecordTimer.elapsedMicroseconds() / 1000.0;
#       endif
#       if RT64_VR
            ElapsedTimer vrSubmitTimer;
#       endif
            ext.workloadGraphicsWorker->execute();
#       if RT64_VR
            vrLastEyeStats.submitMs = vrSubmitTimer.elapsedMicroseconds() / 1000.0;
#       endif
#       if !RT64_VR
            ext.workloadGraphicsWorker->wait();
            workerMutex.unlock();

            // Update the GPU profiler with the results from the timestamps of the frame.
            queryPool->queryResults();
            const uint64_t *frameTimestamps = queryPool->getResults();
            rendererGPUProfiler.log(double(frameTimestamps[1] - frameTimestamps[0]) / 1000000.0);

            // Indicate to the texture cache it's safe to delete the textures if no locks are active.
            ext.textureCache->decrementLock();
        }

        if ((overrideTarget != nullptr) && !usingMSAA) {
            targetManager.removeOverride(overrideTargetKey);
        }

        framebufferRenderer->advanceFrame(workloadConfig.raytracingEnabled);
        rendererCPUProfiler.end();
        rendererCPUProfiler.log();
        rendererCPUProfiler.reset();
#       else
            // The last eye pass of a display frame isn't waited for here: the host ends the frame
            // while the GPU works, and the next frame finishes it after xrWaitFrame.
            workerMutex.unlock();
            if (vrActiveSlot != nullptr) {
                vrActiveSlot->passMarks = passTimes ? passMarks : VrPassMarks();
                const std::scoped_lock slotLock(vrSubmissionMutex);
                vrEyeSlotRing.submit(vrActiveSlotIndex, uint32_t(vrEye));
            }
            else {
                vrPendingPassTimes = passTimes;
                vrPendingFinish = true;
                if (!vrDeferSubmission) {
                    threadVrFinishSubmission();
                }
            }
        }

        if ((overrideTarget != nullptr) && !usingMSAA) {
            targetManager.removeOverride(overrideTargetKey);
        }

        framebufferRenderer->advanceFrame(workloadConfig.raytracingEnabled);
        rendererCPUProfiler.end();
        rendererCPUProfiler.log();
        rendererCPUProfiler.reset();
#       endif
#   endif
    }

#if RT64_VR
    void WorkloadQueue::threadVrForgetRightImages(const Workload *workload, uint32_t exceptAddress) {
        const std::scoped_lock lock(ext.sharedResources->workloadMutex);
        for (auto &it : vrRightImages) {
            bool drawnTo = (workload == nullptr);
            for (uint32_t f = 0; !drawnTo && (f < workload->fbPairCount); f++) {
                const FramebufferPair &fbPair = workload->fbPairs[f];
                drawnTo = !fbPair.drawColorRect.isEmpty() && (fbPair.colorImage.address == it.second.address);
            }

            if (drawnTo && ((workload == nullptr) || (it.second.address != exceptAddress))) {
                it.second.drawn = false;
            }
        }
    }

    bool WorkloadQueue::threadVrIsStill(const Workload &workload, const RenderTargetKey &targetKey) const {
        // A picture that the game has drawn before, laid out over the frame: it stands still behind a
        // menu, as in Ocarina of Time. The menu is made to fit it, and its camera isn't the world's.
        // Before that the game may work something out in its finished frame, in another format. No TV
        // ever shows that one, and the picture for the menu has to be drawn as the menu is.
        if (targetKey.isEmpty()) {
            return false;
        }

        const DrawData &drawData = workload.drawData;
        const int64_t frameHeight = (workload.viFbSize[1] > 0) ? int64_t(workload.viFbSize[1]) : 240;
        const int64_t frameArea = int64_t(targetKey.width) * 4 * frameHeight * 4;
        int64_t area = 0;
        int32_t drawnSiz = -1;
        bool depth = false;
        for (uint32_t f = 0; f < workload.fbPairCount; f++) {
            const FramebufferPair &fbPair = workload.fbPairs[f];
            if ((fbPair.colorImage.address != targetKey.address) || (fbPair.colorImage.width != targetKey.width) || fbPair.drawColorRect.isEmpty()) {
                continue;
            }

            if ((drawnSiz >= 0) && (drawnSiz != int32_t(fbPair.colorImage.siz))) {
                return true;
            }

            drawnSiz = fbPair.colorImage.siz;
            depth = depth || fbPair.depthRead || fbPair.depthWrite;
        }

        // Mario Golf has such a picture of the course behind the player: a scene, with depth.
        if (depth) {
            return false;
        }

        for (uint32_t f = 0; f < workload.fbPairCount; f++) {
            const FramebufferPair &fbPair = workload.fbPairs[f];
            if ((fbPair.colorImage.address != targetKey.address) || (fbPair.colorImage.width != targetKey.width) || (fbPair.colorImage.siz != targetKey.siz)) {
                continue;
            }

            for (uint32_t p = 0; p < fbPair.projectionCount; p++) {
                const Projection &proj = fbPair.projections[p];
                if ((proj.type == Projection::Type::Perspective) && (proj.gameCallCount > 0)) {
                    return false;
                }

                for (uint32_t d = 0; (d < proj.gameCallCount) && (proj.type == Projection::Type::Rectangle); d++) {
                    const DrawCall &desc = proj.gameCalls[d].callDesc;
                    bool drawnBefore = false;
                    for (uint32_t t = 0; t < desc.tileCount; t++) {
                        drawnBefore = drawnBefore || drawData.callTiles[desc.tileIndex + t].tileCopyUsed;
                    }

                    if (drawnBefore && !desc.rect.isEmpty()) {
                        area += int64_t(desc.rect.lrx - desc.rect.ulx) * int64_t(desc.rect.lry - desc.rect.uly);
                    }
                }

                if (area * 10 >= frameArea * 6) {
                    return true;
                }
            }
        }

        return false;
    }

    bool WorkloadQueue::threadVrIsAside(const Workload &workload, const RenderTargetKey &targetKey) const {
        // Not for long: a menu may have no camera either, and a black screen is one rectangle.
        if ((vrSceneCameras == 0) || (vrAsides >= VrAsidesMax)) {
            return false;
        }

        bool fillsOnly = true;
        for (uint32_t f = 0; f < workload.fbPairCount; f++) {
            const FramebufferPair &fbPair = workload.fbPairs[f];
            fillsOnly = fillsOnly && ((fbPair.gameCallCount == 0) || fbPair.fillRectOnly);
            for (uint32_t p = 0; p < fbPair.projectionCount; p++) {
                const Projection &proj = fbPair.projections[p];
                if ((proj.type == Projection::Type::Perspective) && (proj.gameCallCount > 0)) {
                    return false;
                }
            }
        }

        return targetKey.isEmpty() || fillsOnly;
    }

    bool WorkloadQueue::threadVrIsSplit(const Workload &workload, uint32_t mainColorAddress) {
        // More of the frame before this one: the same image, before the game has shown it. Games
        // that draw in turn into several images never do two frames in one.
        const bool again = (mainColorAddress != 0) && (mainColorAddress == vrSceneAddress);
        if (again && ((workload.presentId == vrScenePresentId) || vrSceneTurns)) {
            vrSplitCount = std::min(vrSplitCount + 2, 2 * VrSplitEnough);
        }
        else if (vrSplitCount > 0) {
            vrSplitCount--;
        }

        // Every picture for a while, or a single one that was drawn twice would do it.
        vrSplit = vrSplit ? (vrSplitCount > 0) : (vrSplitCount >= VrSplitEnough);

        if (mainColorAddress != 0) {
            vrSceneTurns = !again && (vrSceneAddress != 0);
            vrSceneAddress = mainColorAddress;
            vrScenePresentId = workload.presentId;
        }

        return vrSplit;
    }

    void WorkloadQueue::threadVrMoveBarrier(int heldCursor) {
        // The scene before this one is at most VrAsidesMax + 1 back, and stays too: its cameras are read.
        const int size = int(workloads.size());
        static_assert(WORKLOAD_QUEUE_SIZE >= (WORKLOAD_QUEUE_AHEAD - 1) + int(VrAsidesMax) + int(VrAsidesMax) + 1);
        const std::scoped_lock<std::mutex> cursorLock(cursorMutex);
        barrierCursor = (heldCursor + WORKLOAD_QUEUE_AHEAD - 1 + int(vrAsides)) % size;
    }

    void WorkloadQueue::threadVrTrackClears(const Workload &workload, uint32_t mainColorAddress, bool aside) {
        if (!aside) {
            // The frame's own clear counts too: it is seen by the first eye that is drawn after it.
            vrStartDepth = 0;
            std::unordered_set<uint32_t> filled = vrFilled;
            for (uint32_t f = 0; f < workload.fbPairCount; f++) {
                const FramebufferPair &fbPair = workload.fbPairs[f];
                if (fbPair.fillRectOnly) {
                    filled.insert(fbPair.colorImage.address);
                }
                else if (fbPair.depthRead || fbPair.depthWrite) {
                    vrStartDepth = (filled.count(fbPair.depthImage.address) > 0) ? fbPair.depthImage.address : 0;
                    break;
                }
            }

            vrStartColor = (vrAsideFilled.count(mainColorAddress) > 0) ? mainColorAddress : 0;
            vrAsideFilled.clear();
        }

        for (uint32_t f = 0; f < workload.fbPairCount; f++) {
            const FramebufferPair &fbPair = workload.fbPairs[f];
            if (fbPair.drawColorRect.isEmpty()) {
                continue;
            }

            if (fbPair.fillRectOnly) {
                vrFilled.insert(fbPair.colorImage.address);
                if (aside) {
                    vrAsideFilled.insert(fbPair.colorImage.address);
                }
            }
            else {
                vrFilled.erase(fbPair.colorImage.address);
                vrAsideFilled.erase(fbPair.colorImage.address);
            }

            if (fbPair.depthWrite) {
                vrFilled.erase(fbPair.depthImage.address);
            }
        }
    }

    void WorkloadQueue::threadVrFindSky(Workload &workload) const {
        // What the camera draws before the frame's first depth test is behind all of it, however near
        // its vertices are: many games draw the sky as a small box around the camera. Only with the
        // camera inside it, so that a floor drawn that way is no sky. The sun and the moon go with
        // the box they are drawn over; what writes depth has to be around the camera by itself.
        DrawData &drawData = workload.drawData;
        std::vector<uint8_t> &sky = drawData.vrSkyTransforms;
        sky.assign(drawData.worldTransforms.size(), 0);
        uint32_t groups[2] = {};
        if (vrInfo.cameraFromGroup) {
            vrHost->cameraGroups(groups[0], groups[1]);
        }

        // Around the camera, along the world's axes.
        struct Bounds {
            float low[3] = { FLT_MAX, FLT_MAX, FLT_MAX };
            float high[3] = { -FLT_MAX, -FLT_MAX, -FLT_MAX };
            void add(const float point[3]) {
                for (int c = 0; c < 3; c++) {
                    low[c] = std::min(low[c], point[c]);
                    high[c] = std::max(high[c], point[c]);
                }
            }
            bool around() const {
                return (low[0] < 0.0f) && (high[0] > 0.0f) && (low[1] < 0.0f) && (high[1] > 0.0f) && (low[2] < 0.0f) && (high[2] > 0.0f);
            }
        } all;
        std::map<uint16_t, Bounds> writers;
        bool seenDepth = false;
        for (uint32_t f = 0; f < workload.fbPairCount; f++) {
            const FramebufferPair &fbPair = workload.fbPairs[f];
            for (uint32_t p = 0; p < fbPair.projectionCount; p++) {
                const Projection &proj = fbPair.projections[p];
                if (!ProjectionProcessor::isVrCamera(workload, fbPair, proj, vrInfo.mainColorAddress, groups)) {
                    continue;
                }

                const interop::float4x4 camera = hlslpp::inverse(hlslpp::float4x4(drawData.viewTransforms[proj.transformsIndex]));
                for (uint32_t d = 0; d < proj.gameCallCount; d++) {
                    const GameCall &call = proj.gameCalls[d];
                    seenDepth = seenDepth || call.callDesc.otherMode.zCmp();
                    const bool writes = call.callDesc.otherMode.zUpd();
                    const size_t start = call.meshDesc.faceIndicesStart;
                    const size_t end = std::min(start + call.callDesc.triangleCount * 3, drawData.faceIndices.size());
                    for (size_t i = start; i < end; i++) {
                        const uint32_t v = drawData.faceIndices[i];
                        if ((v >= drawData.worldIndices.size()) || (drawData.worldIndices[v] >= sky.size())) {
                            continue;
                        }

                        const uint16_t t = drawData.worldIndices[v];
                        if (seenDepth) {
                            // A transform the world uses too stays with the world.
                            sky[t] = 0;
                            continue;
                        }

                        sky[t] = 1;
                        const interop::float4x4 &world = drawData.worldTransforms[t];
                        float position[3];
                        for (int c = 0; c < 3; c++) {
                            position[c] = drawData.posFloats[v * 3 + 0] * world[0][c] + drawData.posFloats[v * 3 + 1] * world[1][c] +
                                drawData.posFloats[v * 3 + 2] * world[2][c] + world[3][c] - camera[3][c];
                        }

                        all.add(position);
                        if (writes) {
                            writers[t].add(position);
                        }
                    }
                }
            }
        }

        for (const auto &[t, bounds] : writers) {
            sky[t] = (sky[t] != 0) && bounds.around();
        }

        const bool around = seenDepth && all.around();

        // Diagnostics: RT64_VR_LOG_SKY=<period in game frames> prints what was drawn before the depth.
        static const uint64_t period = (getenv("RT64_VR_LOG_SKY") != nullptr) ? std::max<uint64_t>(1, strtoull(getenv("RT64_VR_LOG_SKY"), nullptr, 10)) : 0;
        static uint64_t count = 0;
        if ((period > 0) && ((count++ % period) == 0)) {
            printf("[vr-sky] game frame %llu: %zu transforms, from %.0f %.0f %.0f to %.0f %.0f %.0f around the camera: %s\n", (unsigned long long)(count - 1),
                size_t(std::count(sky.begin(), sky.end(), 1)), all.low[0], all.low[1], all.low[2], all.high[0], all.high[1], all.high[2], around ? "sky" : "no sky");
            fflush(stdout);
        }

        if (!around) {
            sky.clear();
        }
    }

    void WorkloadQueue::threadVrFindFlatSky(Workload &workload) {
        // Some games draw their sky as a few flat pieces that face the camera and end where the game's
        // view does: F-Zero X's skylines. An eye sees past them. When they cover the top of the frame
        // they are a picture behind the world (threadVrFindBackdrop), seen by the game's own camera.
        DrawData &drawData = workload.drawData;
        if ((vrBackdropPair >= 0) || drawData.vrFrame.isNull()) {
            return;
        }

        uint32_t groups[2] = {};
        if (vrInfo.cameraFromGroup) {
            vrHost->cameraGroups(groups[0], groups[1]);
        }

        struct Piece {
            uint32_t callIndex;
            uint32_t pair;
            std::vector<std::array<float, 4>> points;
            std::vector<uint16_t> transforms;
        };

        std::vector<Piece> pieces;
        std::vector<uint32_t> fills;
        std::vector<uint8_t> world(drawData.worldTransforms.size(), 0);
        uint32_t skyProjection = 0;
        bool seenDepth = false;
        for (uint32_t f = 0; f < workload.fbPairCount; f++) {
            const FramebufferPair &fbPair = workload.fbPairs[f];
            for (uint32_t p = 0; p < fbPair.projectionCount; p++) {
                const Projection &proj = fbPair.projections[p];
                const bool camera = ProjectionProcessor::isVrCamera(workload, fbPair, proj, vrInfo.mainColorAddress, groups);
                if (camera && (skyProjection == 0) && (proj.gameCallCount > 0)) {
                    skyProjection = proj.transformsIndex;
                }

                if ((proj.type != Projection::Type::Perspective) && (proj.type != Projection::Type::Orthographic)) {
                    // Without transforms. What fills the frame before the sky is behind it.
                    for (uint32_t d = 0; (d < proj.gameCallCount) && !seenDepth && (fbPair.colorImage.address == vrInfo.mainColorAddress); d++) {
                        const DrawCall &desc = proj.gameCalls[d].callDesc;
                        if ((desc.otherMode.cycleType() == G_CYC_FILL) && (desc.callIndex < vrCallClass.size())) {
                            fills.emplace_back(desc.callIndex);
                        }
                    }

                    continue;
                }

                for (uint32_t d = 0; d < proj.gameCallCount; d++) {
                    const GameCall &call = proj.gameCalls[d];
                    const size_t start = call.meshDesc.faceIndicesStart;
                    const size_t end = std::min(start + call.callDesc.triangleCount * 3, drawData.faceIndices.size());
                    seenDepth = seenDepth || (camera && call.callDesc.otherMode.zCmp());
                    Piece piece;
                    piece.callIndex = call.callDesc.callIndex;
                    piece.pair = f;
                    bool flat = camera && !seenDepth && !call.callDesc.otherMode.zUpd() && (proj.transformsIndex == skyProjection) && (call.callDesc.triangleCount > 0) &&
                        (call.callDesc.triangleCount <= 8) && (call.callDesc.callIndex < vrCallClass.size()) && (call.callDesc.extendedType == DrawExtendedType::None);
                    float nearest = FLT_MAX, farthest = -FLT_MAX, left = FLT_MAX, right = -FLT_MAX;
                    for (size_t i = start; i < end; i++) {
                        const uint32_t v = drawData.faceIndices[i];
                        if ((v * 3 + 2 >= drawData.posFloats.size()) || (v >= drawData.worldIndices.size()) || (v >= drawData.viewProjIndices.size()) || (drawData.worldIndices[v] >= world.size())) {
                            flat = false;
                            continue;
                        }

                        const uint16_t t = drawData.worldIndices[v];
                        piece.transforms.emplace_back(t);
                        flat = flat && (drawData.viewProjIndices[v] == skyProjection);
                        if (flat) {
                            const interop::float4x4 &m = drawData.worldTransforms[t];
                            const interop::float4x4 &vp = drawData.viewProjTransforms[skyProjection];
                            const float in[4] = { drawData.posFloats[v * 3 + 0], drawData.posFloats[v * 3 + 1], drawData.posFloats[v * 3 + 2], 1.0f };
                            float moved[4] = {};
                            std::array<float, 4> clip = {};
                            for (int c = 0; c < 4; c++) {
                                for (int k = 0; k < 4; k++) {
                                    moved[c] += in[k] * m[k][c];
                                }
                            }

                            for (int c = 0; c < 4; c++) {
                                for (int k = 0; k < 4; k++) {
                                    clip[c] += moved[k] * vp[k][c];
                                }
                            }

                            nearest = std::min(nearest, clip[3]);
                            farthest = std::max(farthest, clip[3]);
                            left = std::min(left, clip[0]);
                            right = std::max(right, clip[0]);
                            piece.points.emplace_back(clip);
                        }
                    }

                    // Facing the camera: about as far away all over. Those beside and behind it belong to
                    // the same sky, and come into the picture when the game turns.
                    if (flat && ((farthest - nearest) <= (right - left + std::fabs(nearest)) * 0.2f)) {
                        pieces.emplace_back(std::move(piece));
                    }
                    else {
                        for (uint16_t t : piece.transforms) {
                            world[t] = 1;
                        }
                    }
                }
            }
        }

        // What shares a transform with the world stays there.
        for (bool dropped = seenDepth; dropped;) {
            dropped = false;
            for (size_t i = 0; i < pieces.size(); i++) {
                const std::vector<uint16_t> &transforms = pieces[i].transforms;
                if (std::any_of(transforms.begin(), transforms.end(), [&](uint16_t t) { return world[t] != 0; })) {
                    for (uint16_t t : transforms) {
                        world[t] = 1;
                    }

                    pieces.erase(pieces.begin() + i);
                    dropped = true;
                    break;
                }
            }
        }

        if (!seenDepth || pieces.empty()) {
            return;
        }

        // How far down the frame they cover all of it.
        constexpr int Columns = 32, Rows = 48;
        const FixedRect &frame = drawData.vrFrame;
        const interop::RSPViewport &viewport = drawData.rspViewports[skyProjection];
        std::array<bool, Columns * Rows> covered = {};
        for (const Piece &piece : pieces) {
            for (size_t i = 0; i + 2 < piece.points.size(); i += 3) {
                float x[3], y[3];
                if ((piece.points[i][3] <= 0.0f) || (piece.points[i + 1][3] <= 0.0f) || (piece.points[i + 2][3] <= 0.0f)) {
                    continue;
                }

                for (int k = 0; k < 3; k++) {
                    const std::array<float, 4> &point = piece.points[i + k];
                    x[k] = ((viewport.translate.x + point[0] / point[3] * viewport.scale.x) * 4.0f - frame.ulx) / float(frame.lrx - frame.ulx) * Columns;
                    y[k] = ((viewport.translate.y - point[1] / point[3] * viewport.scale.y) * 4.0f - frame.uly) / float(frame.lry - frame.uly) * Rows;
                }

                for (int r = 0; r < Rows; r++) {
                    for (int c = 0; c < Columns; c++) {
                        int signs = 0;
                        for (int k = 0; k < 3; k++) {
                            const int n = (k + 1) % 3;
                            signs |= (((x[n] - x[k]) * (float(r) + 0.5f - y[k]) - (y[n] - y[k]) * (float(c) + 0.5f - x[k])) >= 0.0f) ? 1 : 2;
                        }

                        covered[r * Columns + c] = covered[r * Columns + c] || (signs != 3);
                    }
                }
            }
        }

        int rows = 0;
        while ((rows < Rows) && std::all_of(covered.begin() + rows * Columns, covered.begin() + (rows + 1) * Columns, [](bool c) { return c; })) {
            rows++;
        }

        if (rows < 2) {
            return;
        }

        // With the ground such pieces can look like a box around the camera (threadVrFindSky).
        drawData.vrSkyTransforms.clear();
        drawData.vrFlatSkyTransforms.assign(drawData.worldTransforms.size(), 0);
        drawData.vrFlatSkyProjection = skyProjection;
        for (uint32_t callIndex : fills) {
            vrCallClass[callIndex] = VrCallBackdrop;
        }

        for (const Piece &piece : pieces) {
            vrCallClass[piece.callIndex] = VrCallBackdrop;
            vrBackdropPair = std::max(vrBackdropPair, int32_t(piece.pair));
            for (uint16_t t : piece.transforms) {
                drawData.vrFlatSkyTransforms[t] = 1;
            }
        }

        const float imageWidth = float(workload.fbPairs[vrBackdropPair].colorImage.width) * 4.0f;
        const float imageHeight = ((workload.viFbSize[1] > 0) ? float(workload.viFbSize[1]) : 240.0f) * 4.0f;
        vrBackdropRect[0] = float(frame.ulx) / imageWidth;
        vrBackdropRect[1] = float(frame.uly) / imageHeight;
        vrBackdropRect[2] = float(frame.lrx) / imageWidth;
        vrBackdropRect[3] = (float(frame.uly) + float(frame.lry - frame.uly) * float(rows) / Rows) / imageHeight;
        vrBackdropWindow = FixedRect();
    }

    float WorkloadQueue::threadVrNearDistance(const Workload &workload) const {
        // The scene drawn into a few cells with a depth buffer of their own, so that what is hidden
        // doesn't count. First what tests and writes depth: no skies, glows or HUDs. The rest apart:
        // some games draw their ground without, or a whole scene, such as a planet on its own.
        constexpr int Columns = 32;
        constexpr int Rows = 24;
        const DrawData &drawData = workload.drawData;
        std::array<std::array<float, Columns * Rows>, 2> grids;
        grids[0].fill(FLT_MAX);
        grids[1].fill(FLT_MAX);
        uint32_t groups[2] = {};
        if (vrInfo.cameraFromGroup) {
            vrHost->cameraGroups(groups[0], groups[1]);
        }

        for (uint32_t f = 0; f < workload.fbPairCount; f++) {
            const FramebufferPair &fbPair = workload.fbPairs[f];
            for (uint32_t p = 0; p < fbPair.projectionCount; p++) {
                const Projection &proj = fbPair.projections[p];
                if (!ProjectionProcessor::isVrCamera(workload, fbPair, proj, vrInfo.mainColorAddress, groups)) {
                    continue;
                }

                // Some games scale the whole matrix, and w with it.
                const float scale = std::fabs(float(drawData.projTransforms[proj.transformsIndex][2][3]));
                if (scale <= 0.0f) {
                    continue;
                }

                for (uint32_t d = 0; d < proj.gameCallCount; d++) {
                    const GameCall &call = proj.gameCalls[d];
                    const bool depth = call.callDesc.otherMode.zCmp() && call.callDesc.otherMode.zUpd();
                    std::array<float, Columns * Rows> &cells = grids[depth ? 0 : 1];
                    const uint32_t callIndex = call.callDesc.callIndex;
                    if (!depth && (callIndex < vrCallClass.size()) && (vrCallClass[callIndex] != VrCallEye)) {
                        continue;
                    }

                    // Front culling has its corners swapped already (RSP::drawIndexedTri).
                    const bool culled = (call.callDesc.geometryMode & call.callDesc.cullBothMask) != 0;
                    const size_t start = call.meshDesc.faceIndicesStart;
                    const size_t end = std::min(start + call.callDesc.triangleCount * 3, drawData.faceIndices.size());
                    for (size_t i = start; i + 2 < end; i += 3) {
                        float v[3][4];
                        bool valid = true;
                        for (int c = 0; c < 3; c++) {
                            const uint32_t index = drawData.faceIndices[i + c];
                            valid = valid && (index < drawData.posTransformed.size());
                            if (valid && !depth && (index < drawData.worldIndices.size())) {
                                const uint16_t t = drawData.worldIndices[index];
                                valid = (t >= drawData.vrSkyTransforms.size()) || (drawData.vrSkyTransforms[t] == 0);
                            }

                            for (int e = 0; valid && (e < 4); e++) {
                                v[c][e] = drawData.posTransformed[index][e];
                            }
                        }

                        if (!valid) {
                            continue;
                        }

                        // In homogeneous coordinates, so that a corner behind the camera needs no clipping.
                        const auto edge = [&v](int a, int b, float out[3]) {
                            out[0] = v[a][1] * v[b][3] - v[a][3] * v[b][1];
                            out[1] = v[a][3] * v[b][0] - v[a][0] * v[b][3];
                            out[2] = v[a][0] * v[b][1] - v[a][1] * v[b][0];
                        };

                        float edges[3][3];
                        edge(1, 2, edges[0]);
                        edge(2, 0, edges[1]);
                        edge(0, 1, edges[2]);
                        const float det = v[0][0] * edges[0][0] + v[0][1] * edges[0][1] + v[0][3] * edges[0][2];
                        if ((det == 0.0f) || (culled && (det < 0.0f))) {
                            continue;
                        }

                        int left = 0, right = Columns - 1, top = 0, bottom = Rows - 1;
                        if ((v[0][3] > 0.0f) && (v[1][3] > 0.0f) && (v[2][3] > 0.0f)) {
                            const auto range = [&v](int c) {
                                return std::minmax({ v[0][c] / v[0][3], v[1][c] / v[1][3], v[2][c] / v[2][3] });
                            };

                            const auto [xLow, xHigh] = range(0);
                            const auto [yLow, yHigh] = range(1);
                            left = std::max(left, int(std::max(xLow + 1.0f, 0.0f) * 0.5f * Columns));
                            right = std::min(right, int(std::clamp(xHigh + 1.0f, -1.0f, 2.0f) * 0.5f * Columns));
                            top = std::max(top, int(std::max(yLow + 1.0f, 0.0f) * 0.5f * Rows));
                            bottom = std::min(bottom, int(std::clamp(yHigh + 1.0f, -1.0f, 2.0f) * 0.5f * Rows));
                        }

                        for (int row = top; row <= bottom; row++) {
                            const float y = (row + 0.5f) * 2.0f / Rows - 1.0f;
                            for (int column = left; column <= right; column++) {
                                const float x = (column + 0.5f) * 2.0f / Columns - 1.0f;
                                float sum = 0.0f;
                                float z = 0.0f;
                                bool inside = true;
                                for (int c = 0; c < 3 && inside; c++) {
                                    const float weight = (edges[c][0] * x + edges[c][1] * y + edges[c][2]) / det;
                                    inside = weight >= 0.0f;
                                    sum += weight;
                                    z += weight * v[c][2];
                                }

                                if (inside && (sum > 0.0f) && (z >= -1.0f)) {
                                    float &cell = cells[row * Columns + column];
                                    cell = std::min(cell, 1.0f / (sum * scale));
                                }
                            }
                        }
                    }
                }
            }
        }

        const auto nearest = [](std::array<float, Columns * Rows> &cells) {
            const size_t covered = std::count_if(cells.begin(), cells.end(), [](float cell) { return cell < FLT_MAX; });
            if (covered < 8) {
                return 0.0f;
            }

            // A few things in an empty sky are all there is to look at. Something small far in front of
            // the rest, such as the player's vehicle, mustn't stand far apart in the two eyes.
            const auto cell = cells.begin() + std::min(cells.size() / 20, covered / 5);
            std::nth_element(cells.begin(), cell, cells.end());
            const auto small = cells.begin() + std::min(cells.size() / 100, covered / 5);
            std::nth_element(cells.begin(), small, cell + 1);
            return std::min(*cell, *small * 2.0f);
        };

        // The ground counts too, but what only looks near, such as a glow, mustn't push the scene away.
        const float solid = nearest(grids[0]);
        const float loose = nearest(grids[1]);
        return ((solid > 0.0f) && (loose > 0.0f)) ? std::clamp(loose, solid * 0.5f, solid) : std::max(solid, loose);
    }

    RenderTarget *WorkloadQueue::vrRightImage(const RenderTargetKey &key) {
        const auto it = vrRightImages.find(key.hash());
        return ((it != vrRightImages.end()) && it->second.drawn && !it->second.target->isEmpty()) ? it->second.target.get() : nullptr;
    }

    void WorkloadQueue::threadVrFinishSubmission() {
        if (!vrPendingFinish) {
            return;
        }

        vrPendingFinish = false;
        {
            ElapsedTimer waitTimer;
            std::scoped_lock<std::mutex> lock(workerMutex);
            ext.workloadGraphicsWorker->wait();
            vrLastEyeStats.waitMs = waitTimer.elapsedMicroseconds() / 1000.0;
        }

        {
            const bool passTimes = vrPendingPassTimes;
            VrPassMarks &passMarks = GetVrPassMarks();
            queryPool->queryResults();
            const uint64_t *frameTimestamps = queryPool->getResults();
            rendererGPUProfiler.log(double(frameTimestamps[1] - frameTimestamps[0]) / 1000000.0);
            vrLastEyeStats.gpuMs = double(frameTimestamps[1] - frameTimestamps[0]) / 1000000.0;
            vrLastEyeStats.gpuCopyMs = double(frameTimestamps[2] - frameTimestamps[1]) / 1000000.0;
            if (passTimes && (passMarks.count > 1)) {
                vrPassMarkPool->queryResults();
                const uint64_t *marks = vrPassMarkPool->getResults();
                std::string line;
                char item[64];
                for (uint32_t m = 1; m < passMarks.count; m++) {
                    const uint32_t label = passMarks.labels[m - 1];
                    const char *kind = (label >> 8) == 0 ? "setup" : (label >> 8) == 1 ? "dread" : (label >> 8) == 2 ? "dwrite" : (label >> 8) == 3 ? "fb" : (label >> 8) == 4 ? "copy" : "?";
                    snprintf(item, sizeof(item), " %s%u=%.2f", kind, ((label >> 8) == 3) ? (label & 0xFF) : 0u, double(marks[m] - marks[m - 1]) / 1000000.0);
                    line += item;
                }
                fprintf(stdout, "[vr-pass] %u marks:%s\n", passMarks.count, line.c_str());
                fflush(stdout);
            }

            // Indicate to the texture cache it's safe to delete the textures if no locks are active.
            ext.textureCache->decrementLock();
        }

        // A deferred eye pass reports to the host now.
        if (vrPendingEye >= 0) {
            VrEyeStats stats = vrPendingStats;
            stats.gpuMs = vrLastEyeStats.gpuMs;
            stats.gpuCopyMs = vrLastEyeStats.gpuCopyMs;
            stats.waitMs = vrLastEyeStats.waitMs;
            const uint32_t eye = uint32_t(vrPendingEye);
            vrPendingEye = -1;
            vrHost->eyeDone(eye, stats);
        }
    }
#endif

    void WorkloadQueue::threadAdvanceBarrier() {
        std::scoped_lock<std::mutex> cursorLock(cursorMutex);
        barrierCursor = (barrierCursor + 1) % workloads.size();
    }

    void WorkloadQueue::threadAdvanceWorkloadId(uint64_t newWorkloadId) {
        {
            std::scoped_lock<std::mutex> cursorLock(workloadIdMutex);
            workloadId = newWorkloadId;
        }

        workloadIdCondition.notify_all();
    }

    void WorkloadQueue::renderThreadLoop() {
        Thread::setCurrentThreadName("RT64 Workload");

        WorkloadConfiguration workloadConfig;
        int64_t logicalTicks = 0;
        int64_t displayTicks = 0;
        uint32_t originalRateForTicks = 0;
        uint32_t displayRateForTicks = 0;
        int processCursor = -1;
        bool frameReduction = false;
        while (threadsRunning) {
            {
                std::unique_lock<std::mutex> cursorLock(cursorMutex);
                cursorCondition.wait(cursorLock, [&]() {
                    return (writeCursor != threadCursor) || !threadsRunning;
                });

                if (threadsRunning) {
                    processCursor = threadCursor;
                    threadCursor = (threadCursor + 1) % workloads.size();
                }
            }

            if (processCursor >= 0) {
                std::unique_lock<std::mutex> threadLock(threadMutex);
                Workload &workload = workloads[processCursor];
                ext.presentQueue->waitForPresentId(workload.presentId);

                if (!threadsRunning) {
                    continue;
                }

                ElapsedTimer workloadTimer;
                workloadProfiler.start();
                threadConfigurationUpdate(workload.viFbSize, workloadConfig);

                // FIXME: This is a very hacky way to find out if we need to advance the frame if the workload was paused for the first time.
                if (!workload.paused || (!gameFrames[curFrameIndex].workloads.empty() && (gameFrames[curFrameIndex].workloads[0] != (uint32_t)processCursor))) {
                    prevFrameIndex = curFrameIndex;
                    curFrameIndex = (curFrameIndex + 1) % gameFrames.size();
                }
                
                // TODO: The frame detection needs to be more elaborate than just matching one workload to one frame.
                GameFrame &curFrame = gameFrames[curFrameIndex];
                const GameFrame &prevFrame = gameFrames[prevFrameIndex];
                uint32_t workloadIndex = processCursor;
                curFrame.set(*this, &workloadIndex, 1);

                // Detect the color image to interpolate for this workload.
                RenderTargetKey interpolationTargetKey;
                int32_t interpolationTargetFbPairIndex = -1;
                {
                    std::scoped_lock<std::mutex> managerLock(ext.sharedResources->managerMutex);
                    FramebufferManager &fbManager = ext.sharedResources->framebufferManager;
                    std::vector<uint32_t> &colorVector = ext.sharedResources->colorImageAddressVector;
                    std::unordered_set<uint32_t> &colorSet = ext.sharedResources->colorImageAddressSet;
                    colorVector.clear();
                    colorSet.clear();
                    for (int32_t f = workload.fbPairCount - 1; f >= 0; f--) {
                        const FramebufferPair &fbPair = workload.fbPairs[f];
                        bool interpolationCandidate = fbPair.earlyPresentCandidate();
                        if (fbPair.drawColorRect.isEmpty()) {
                            continue;
                        }

                        const auto &colorImg = fbPair.colorImage;
                        if (colorSet.find(colorImg.address) != colorSet.end()) {
                            continue;
                        }
                        else {
                            if (interpolationCandidate) {
                                colorVector.push_back(colorImg.address);
                            }

                            colorSet.insert(colorImg.address);
                        }

                        if (!interpolationCandidate || !interpolationTargetKey.isEmpty()) {
                            continue;
                        }

                        Framebuffer *interpolationFb = fbManager.find(colorImg.address);
                        if ((interpolationFb != nullptr) && interpolationFb->interpolationEnabled) {
                            interpolationTargetKey.fbType = Framebuffer::Type::Color;
                            interpolationTargetKey.address = fbPair.colorImage.address;
                            interpolationTargetKey.siz = fbPair.colorImage.siz;
                            interpolationTargetKey.width = fbPair.colorImage.width;
                            interpolationTargetFbPairIndex = f;
                        }
                    }
                }

                float prevFrameWeight = 0.0f;
                float curFrameWeight = 1.0f;
                float deltaTimeMs = 1.0f / 30.0f;
                const bool requiresFrameMatching = (workloadConfig.targetRate > 0) || workloadConfig.raytracingEnabled;
                bool generateInterpolatedFrames = false;
                bool velocityUploaderUsed = false;
                bool tileInterpolationUsed = false;
                bool lookAtInterpolationUsed = false;
                if (requiresFrameMatching) {
                    matchingProfiler.reset();
                    matchingProfiler.start();
                    curFrame.match(ext.workloadGraphicsWorker, *this, prevFrame, ext.workloadVelocityUploader, velocityUploaderUsed, tileInterpolationUsed, lookAtInterpolationUsed);
                    matchingProfiler.end();
                    matchingProfiler.log();

                    const bool displayRateAboveOriginal = (workload.viOriginalRate > 0) && (workloadConfig.targetRate > workload.viOriginalRate);
                    generateInterpolatedFrames = !workload.paused && displayRateAboveOriginal && !interpolationTargetKey.isEmpty();

                    const bool resetTicks = !generateInterpolatedFrames || (originalRateForTicks != workload.viOriginalRate) || (displayRateForTicks != workloadConfig.targetRate) || !displayRateAboveOriginal;
                    if (resetTicks) {
                        logicalTicks = 0;
                        displayTicks = 0;
                        originalRateForTicks = workload.viOriginalRate;
                        displayRateForTicks = workloadConfig.targetRate;
                    }
                }

                // Estimate amount of frames to render based on how many display frames it'd take to reach the next logical frame.
                uint32_t displayFrames = 1;
                if (generateInterpolatedFrames) {
                    logicalTicks += workloadConfig.targetRate;
                    displayFrames = uint32_t((logicalTicks - displayTicks) / workload.viOriginalRate);
                    deltaTimeMs = 1.0f / float(workloadConfig.targetRate);

                    if ((displayFrames > 1) && frameReduction) {
                        displayTicks += workload.viOriginalRate;
                        displayFrames--;
                        frameReduction = false;
                    }

                    assert((logicalTicks > displayTicks) && "Logical ticks must always remain bigger than the display ticks.");
                    assert(((logicalTicks - displayTicks) <= (workloadConfig.targetRate + workload.viOriginalRate)) && "The gap between logical ticks and display ticks can't be bigger than the target rate.");
                    assert((displayFrames > 0) && "At least one display frame must be generated.");
                }
                else if (workload.viOriginalRate > 0) {
                    deltaTimeMs = 1.0f / float(workload.viOriginalRate);
                }

                ext.sharedResources->viOriginalRate = workload.viOriginalRate;
                
                // Get the current and previous set of frame counters. The other set can be in use by the present queue. Skip if no new present event has arrived before this workload event.
                InterpolatedFrameCounters &prevFrameCounters = ext.sharedResources->interpolatedFrames[ext.sharedResources->interpolatedFramesIndex];
                const bool useDifferentCounters = (lastPresentId != workload.presentId);
                if (useDifferentCounters) {
                    ext.sharedResources->interpolatedFramesIndex = ext.sharedResources->interpolatedFramesIndex ^ 1;
                    lastPresentId = workload.presentId;
                }
                // If the same set of counters is used, we wait until the presentation of its targets is finished so the targets are available to use. Waiting is ignored
                // if the frame counter has never presented anything yet, as it'll only be a valid value if the previous present event actually did something.
                else if (generateInterpolatedFrames) {
                    std::unique_lock<std::mutex> interpolatedLock(ext.sharedResources->interpolatedMutex);
                    ext.sharedResources->interpolatedCondition.wait(interpolatedLock, [&]() {
                        return (prevFrameCounters.presented == 0) || (prevFrameCounters.presented >= prevFrameCounters.available);
                    });
                }

                InterpolatedFrameCounters &curFrameCounters = ext.sharedResources->interpolatedFrames[ext.sharedResources->interpolatedFramesIndex];
                curFrameCounters.skipped = false;
                curFrameCounters.presented = 0;
                curFrameCounters.available = 0;
                curFrameCounters.count = displayFrames;

                // Create as many render targets as required to store the interpolated targets.
                auto &interpolatedTargets = ext.sharedResources->interpolatedColorTargets;
                const bool usingMSAA = (ext.sharedResources->renderTargetManager.multisampling.sampleCount > 1);
                const bool usesHDR = ext.sharedResources->renderTargetManager.usesHDR;
                uint32_t requiredFrames = (usingMSAA && generateInterpolatedFrames) ? displayFrames : (displayFrames - 1);
                if ((requiredFrames > 0) && (interpolatedTargets.size() < requiredFrames)) {
                    uint32_t previousSize = uint32_t(interpolatedTargets.size());
                    interpolatedTargets.resize(requiredFrames);
                    for (uint32_t i = previousSize; i < requiredFrames; i++) {
                        interpolatedTargets[i] = std::make_unique<RenderTarget>(interpolationTargetKey.address, Framebuffer::Type::Color, RenderMultisampling(), usesHDR);
                    }
                }
                
                const int64_t originalTimeMicro = (workload.viOriginalRate > 0) ? (1000000 / workload.viOriginalRate) : 0;
                const int64_t setupTimeMicro = workloadTimer.elapsedMicroseconds();
                const int64_t adjustedTimeWindowMicro = originalTimeMicro - setupTimeMicro;
                const int64_t maxTimePerFrameMicro = adjustedTimeWindowMicro / displayFrames;
                bool skippedFrames = false;
                bool skipWorkloadNow = false;
                uint32_t targetIndex = 0;
                uint32_t framesRendered = 0;
                int64_t renderTimeTotalMicro = 0;
                for (uint32_t frame = 0; (frame < displayFrames) && !skipWorkloadNow; frame++) {
                    // Evaluate if this frame should be skipped. Measure the current time and compare it to what frame is estimated should be have been rendered by now.
                    if ((frame > 0) && (originalTimeMicro > 0)) {
                        const int64_t currentTimeMicro = workloadTimer.elapsedMicroseconds() - setupTimeMicro;
                        const int64_t expectedTimeMicro = frame * maxTimePerFrameMicro;
                        const int64_t measuredFrameMicro = renderTimeTotalMicro / framesRendered;
                        if ((currentTimeMicro > expectedTimeMicro) || ((currentTimeMicro + measuredFrameMicro) > adjustedTimeWindowMicro)) {
                            displayTicks += workload.viOriginalRate;
                            skippedFrames = true;
                            continue;
                        }
                    }

                    RenderTarget *overrideTarget = nullptr;
                    uint32_t overrideModifier = 0;
                    if (generateInterpolatedFrames) {
                        prevFrameWeight = std::clamp((workloadConfig.targetRate + displayTicks - logicalTicks) / float(workloadConfig.targetRate), 0.0f, 1.0f);
                        displayTicks += workload.viOriginalRate;
                        curFrameWeight = std::clamp((workloadConfig.targetRate + displayTicks - logicalTicks) / float(workloadConfig.targetRate), 0.0f, 1.0f);

                        // Override the render target.
                        if (usingMSAA || (frame > 0)) {
                            overrideTarget = interpolatedTargets[targetIndex].get();
                            overrideModifier = (targetIndex + 1);

                            if (useDifferentCounters && (prevFrameCounters.available > 0) && (targetIndex < prevFrameCounters.available)) {
                                // Wait until the target has finished presenting if the alternate frame counter (used by the present queue) is making use of this target.
                                std::unique_lock<std::mutex> interpolatedLock(ext.sharedResources->interpolatedMutex);
                                ext.sharedResources->interpolatedCondition.wait(interpolatedLock, [&]() {
                                    frameReduction = frameReduction || (prevFrameCounters.presented <= targetIndex);
                                    return prevFrameCounters.presented > targetIndex;
                                });
                            }

                            targetIndex++;
                        }
                    }
                    else if (workload.paused) {
                        curFrameWeight = workload.debuggerRenderer.interpolationWeight;
                        prevFrameWeight = 1.0f - curFrameWeight;
                    }
                    else {
                        prevFrameWeight = 0.0f;
                        curFrameWeight = 1.0f;
                    }

                    const bool uploadExtras = (frame == 0) && workloadConfig.raytracingEnabled;
                    if (uploadExtras) {
                        BufferUploader::Upload extrasUpload = { workload.drawData.extraParams.data(), { 0, workload.drawData.extraParams.size() }, sizeof(interop::ExtraParams), RenderBufferFlag::STORAGE, {}, &workload.drawBuffers.extraParamsBuffer };
                        ext.workloadExtrasUploader->submit(ext.workloadGraphicsWorker, { extrasUpload });
                    }

                    int64_t renderTimeMicro = workloadTimer.elapsedMicroseconds();
                    threadRenderFrame(curFrame, prevFrame, workloadConfig, workload.debuggerRenderer, workload.debuggerCamera, curFrameWeight, prevFrameWeight, deltaTimeMs,
                        interpolationTargetKey, interpolationTargetFbPairIndex, overrideTarget, overrideModifier, velocityUploaderUsed, uploadExtras, tileInterpolationUsed, lookAtInterpolationUsed);

                    // Add total time the frame took to render.
                    renderTimeTotalMicro += workloadTimer.elapsedMicroseconds() - renderTimeMicro;

                    // After one frame is rendered, we indicate the workload has been processed so the present thread can start presenting frames as soon as it can.
                    if (frame == 0) {
                        threadAdvanceWorkloadId(workload.workloadId);
                    }

                    // For every additional frame, we increase the frames available and notify the present queue.
                    if (generateInterpolatedFrames && (usingMSAA || (frame > 0))) {
                        {
                            std::scoped_lock<std::mutex> cursorLock(cursorMutex);
                            skipWorkloadNow = ((frame + 1) < displayFrames) && (writeCursor != threadCursor);
                        }

                        {
                            std::scoped_lock<std::mutex> managerLock(ext.sharedResources->interpolatedMutex);
                            curFrameCounters.skipped = skipWorkloadNow;
                            curFrameCounters.available++;
                        }

                        // Add the amount of display ticks that correspond to the remaining frames.
                        if (skipWorkloadNow) {
                            displayTicks += workload.viOriginalRate * (displayFrames - (frame + 1));
                        }

                        ext.sharedResources->interpolatedCondition.notify_all();
                    }

                    framesRendered++;
                }

                // The interpolated frames leave the real render targets of the presented framebuffer holding a blended frame: without
                // MSAA the first displayed frame (which is only part of the way to the current frame) is rendered into them and the rest
                // go to the interpolated targets, and with MSAA the last frame that was rendered before frames got skipped stays in them.
                // Anything that reads those targets afterwards (framebuffer copies and readbacks the game does on the next frame, like
                // the pause menu player pre-render in Ocarina of Time) would capture a blend of two poses, so render the exact current
                // frame into the real targets when they don't hold it already.
                if (generateInterpolatedFrames && (framesRendered > 0)) {
                    const bool realTargetsExact = usingMSAA ? (curFrameWeight >= 1.0f) : (displayFrames == 1);
                    if (!realTargetsExact) {
                        threadRenderFrame(curFrame, prevFrame, workloadConfig, workload.debuggerRenderer, workload.debuggerCamera, 1.0f, 0.0f, deltaTimeMs,
                            interpolationTargetKey, interpolationTargetFbPairIndex, nullptr, 0, velocityUploaderUsed, false, tileInterpolationUsed, lookAtInterpolationUsed);
                    }
                }

                // Set the skipped parameter on the frame counter if the workload wasn't skipped but some of its frames were.
                if (skippedFrames && !skipWorkloadNow) {
                    {
                        std::scoped_lock<std::mutex> managerLock(ext.sharedResources->interpolatedMutex);
                        curFrameCounters.skipped = true;
                    }

                    ext.sharedResources->interpolatedCondition.notify_all();
                }

                threadConfigurationValidate();

                if (!workload.paused) {
                    threadAdvanceBarrier();
                }

                processCursor = -1;
                workloadProfiler.end();
                workloadProfiler.log();
                workloadProfiler.reset();
            }
        }
    }
    
#if RT64_VR
    void WorkloadQueue::threadDetectInterpolationTarget(const Workload &workload, RenderTargetKey &interpolationTargetKey, int32_t &interpolationTargetFbPairIndex) {
        // The same detection as renderThreadLoop: the newest color image the present queue showed
        // early, which is the frame's main color image.
        std::scoped_lock<std::mutex> managerLock(ext.sharedResources->managerMutex);
        FramebufferManager &fbManager = ext.sharedResources->framebufferManager;
        std::vector<uint32_t> &colorVector = ext.sharedResources->colorImageAddressVector;
        std::unordered_set<uint32_t> &colorSet = ext.sharedResources->colorImageAddressSet;
        const auto setTarget = [&](int32_t f) {
            const auto &colorImg = workload.fbPairs[f].colorImage;
            interpolationTargetKey.fbType = Framebuffer::Type::Color;
            interpolationTargetKey.address = colorImg.address;
            interpolationTargetKey.siz = colorImg.siz;
            interpolationTargetKey.width = colorImg.width;
            interpolationTargetFbPairIndex = f;
        };

        int32_t shownFbPairIndex = -1;
        colorVector.clear();
        colorSet.clear();
        for (int32_t f = workload.fbPairCount - 1; f >= 0; f--) {
            const FramebufferPair &fbPair = workload.fbPairs[f];
            bool interpolationCandidate = fbPair.earlyPresentCandidate();
            if (fbPair.drawColorRect.isEmpty()) {
                continue;
            }

            const auto &colorImg = fbPair.colorImage;
            if (colorSet.find(colorImg.address) != colorSet.end()) {
                continue;
            }
            else {
                if (interpolationCandidate) {
                    colorVector.push_back(colorImg.address);
                }

                colorSet.insert(colorImg.address);
            }

            if (!interpolationCandidate || !interpolationTargetKey.isEmpty()) {
                continue;
            }

            Framebuffer *interpolationFb = fbManager.find(colorImg.address);
            if (interpolationFb == nullptr) {
                continue;
            }

            if (interpolationFb->interpolationEnabled) {
                setTarget(f);
            }
            else if ((shownFbPairIndex < 0) && interpolationFb->vrShown) {
                shownFbPairIndex = f;
            }
        }

        // Presented early goes by a frame's last workload only. In games that draw a frame in several
        // it is the image that has been on the screen before.
        if (interpolationTargetKey.isEmpty() && (shownFbPairIndex >= 0)) {
            setTarget(shownFbPairIndex);
        }
    }

    void WorkloadQueue::threadVrFindOwnViews(Workload &workload, uint32_t mainColorAddress) const {
        // A perspective view that is seen in less than an eighth of the frame, and from elsewhere than
        // the first larger one, is a model on the HUD. A room behind a door has the camera's view, and
        // each half or quarter of a split screen is larger.
        DrawData &drawData = workload.drawData;
        drawData.vrOwnViews.assign(drawData.viewTransforms.size(), 0);
        const float frameHeight = (workload.viFbSize[1] > 0) ? float(workload.viFbSize[1]) : 240.0f;
        const uint32_t anyGroup[2] = {};
        drawData.vrFrame = FixedRect();
        FixedRect whole;
        for (uint32_t f = 0; (f < workload.fbPairCount) && (mainColorAddress != 0); f++) {
            const FramebufferPair &fbPair = workload.fbPairs[f];
            if (fbPair.colorImage.address != mainColorAddress) {
                continue;
            }

            const FixedRect image(0, 0, int32_t(fbPair.colorImage.width) * 4, int32_t(frameHeight * 4.0f));
            const auto area = [](const FixedRect &r) { return int64_t(r.width(false, true)) * r.height(false, true); };
            for (uint32_t p = 0; p < fbPair.projectionCount; p++) {
                const Projection &proj = fbPair.projections[p];
                if (proj.scissorRect.isNull() || !ProjectionProcessor::isVrCamera(workload, fbPair, proj, mainColorAddress, anyGroup)) {
                    continue;
                }

                // Most of the image both ways: not one player's part of a split screen.
                const FixedRect seen = proj.scissorRect.intersection(image);
                if (!seen.isNull() && (seen.width(false, true) * 10 >= image.width(false, true) * 6) && (seen.height(false, true) * 10 >= image.height(false, true) * 6) &&
                    (drawData.vrFrame.isNull() || (area(seen) > area(drawData.vrFrame))))
                {
                    drawData.vrFrame = seen;
                }
            }

            whole = image;
        }

        if (drawData.vrFrame.isNull()) {
            drawData.vrFrame = whole;
        }

        const interop::float4x4 *cameraView = nullptr;
        for (int pass = 0; pass < 2; pass++) {
            for (uint32_t f = 0; f < workload.fbPairCount; f++) {
                const FramebufferPair &fbPair = workload.fbPairs[f];
                for (uint32_t p = 0; p < fbPair.projectionCount; p++) {
                    const Projection &proj = fbPair.projections[p];
                    if (proj.scissorRect.isNull() || (proj.transformsIndex >= drawData.vrOwnViews.size()) || !ProjectionProcessor::isVrCamera(workload, fbPair, proj, mainColorAddress, anyGroup)) {
                        continue;
                    }

                    static const int16_t unitRatios[4] = { -1, -1, 1, 1 };
                    const FixedRect seen = proj.scissorRect.intersection(drawData.rspViewports[proj.transformsIndex].rect(unitRatios));
                    const float area = seen.isNull() ? 0.0f : float(seen.width(false, true)) * float(seen.height(false, true));
                    const bool small = (area * 8.0f < float(fbPair.colorImage.width) * frameHeight);
                    const interop::float4x4 &view = drawData.viewTransforms[proj.transformsIndex];
                    if (pass == 0) {
                        cameraView = ((cameraView == nullptr) && !small) ? &view : cameraView;
                        continue;
                    }

                    if (small && (cameraView != nullptr)) {
                        bool same = true;
                        for (int r = 0; r < 4; r++) {
                            for (int c = 0; c < 4; c++) {
                                const float a = view[r][c], b = (*cameraView)[r][c];
                                same = same && (std::fabs(a - b) <= 1e-3f * std::max(1.0f, std::fabs(b)));
                            }
                        }

                        drawData.vrOwnViews[proj.transformsIndex] = same ? 0 : 1;
                    }
                }
            }
        }
    }

    void WorkloadQueue::threadVrClassifyCamera(const Workload &workload, uint32_t mainColorAddress) {
        // The game camera: perspective projections drawn into the main color image that carry the
        // camera's matrix group, or, when none does, every perspective projection drawn there.
        uint32_t groups[2] = {};
        vrHost->cameraGroups(groups[0], groups[1]);
        const uint32_t anyGroup[2] = {};
        uint32_t inGroup = 0;
        uint32_t anyPerspective = 0;
        for (uint32_t f = 0; f < workload.fbPairCount; f++) {
            const FramebufferPair &fbPair = workload.fbPairs[f];
            for (uint32_t p = 0; p < fbPair.projectionCount; p++) {
                const Projection &proj = fbPair.projections[p];
                if (proj.scissorRect.isNull()) {
                    continue;
                }

                if (ProjectionProcessor::isVrCamera(workload, fbPair, proj, mainColorAddress, groups)) {
                    inGroup++;
                }
                else if (ProjectionProcessor::isVrCamera(workload, fbPair, proj, mainColorAddress, anyGroup)) {
                    anyPerspective++;
                }
            }
        }

        vrInfo.mainColorAddress = mainColorAddress;
        vrInfo.cameraFromGroup = (inGroup > 0);
        vrInfo.cameraProjections = (inGroup > 0) ? inGroup : anyPerspective;

        // The camera's own view this frame (uninterpolated): the first projection of the primary
        // group, else of the secondary group, else the first perspective one.
        vrInfo.cameraViewValid = false;
        const uint32_t primaryOnly[2] = { groups[0], 0 };
        const uint32_t secondaryOnly[2] = { groups[1], 0 };
        const uint32_t *searchGroups[3] = { primaryOnly, secondaryOnly, anyGroup };
        for (uint32_t s = 0; (s < 3) && !vrInfo.cameraViewValid; s++) {
            if ((s < 2) && (searchGroups[s][0] == 0)) {
                continue;
            }

            for (uint32_t f = 0; (f < workload.fbPairCount) && !vrInfo.cameraViewValid; f++) {
                const FramebufferPair &fbPair = workload.fbPairs[f];
                for (uint32_t p = 0; p < fbPair.projectionCount; p++) {
                    const Projection &proj = fbPair.projections[p];
                    if (proj.scissorRect.isNull() || (proj.transformsIndex >= workload.drawData.viewTransforms.size()) ||
                        !ProjectionProcessor::isVrCamera(workload, fbPair, proj, mainColorAddress, searchGroups[s]))
                    {
                        continue;
                    }

                    const interop::float4x4 &view = workload.drawData.viewTransforms[proj.transformsIndex];
                    for (int r = 0; r < 4; r++) {
                        for (int c = 0; c < 4; c++) {
                            vrInfo.cameraView[r * 4 + c] = view[r][c];
                        }
                    }

                    vrInfo.cameraViewValid = true;
                    break;
                }
            }
        }
        threadVrClassifyCalls(workload, mainColorAddress, vrInfo.cameraFromGroup ? groups : anyGroup);

        // Diagnostics: the height of the model around a point (the player), for settling the world
        // scale. Vertices count when they and their model matrix's origin are near the point.
        float center[3];
        float radius = 0.0f;
        if ((vrInfo.cameraProjections > 0) && vrHost->wantPlayerExtent(center, radius)) {
            std::vector<bool> cameraTransforms(workload.drawData.viewProjTransforms.size(), false);
            const uint32_t *useGroups = vrInfo.cameraFromGroup ? groups : anyGroup;
            for (uint32_t f = 0; f < workload.fbPairCount; f++) {
                const FramebufferPair &fbPair = workload.fbPairs[f];
                for (uint32_t p = 0; p < fbPair.projectionCount; p++) {
                    const Projection &proj = fbPair.projections[p];
                    if (ProjectionProcessor::isVrCamera(workload, fbPair, proj, mainColorAddress, useGroups) && (proj.transformsIndex < cameraTransforms.size())) {
                        cameraTransforms[proj.transformsIndex] = true;
                    }
                }
            }

            const DrawData &drawData = workload.drawData;
            const size_t vertexCount = std::min({ drawData.posFloats.size() / 3, drawData.viewProjIndices.size(), drawData.worldIndices.size() });
            float minY = 1e30f, maxY = -1e30f;
            uint32_t counted = 0;
            const float radiusSq = radius * radius;
            for (size_t v = 0; v < vertexCount; v++) {
                const uint16_t viewProjIndex = drawData.viewProjIndices[v];
                const uint16_t worldIndex = drawData.worldIndices[v];
                if ((viewProjIndex >= cameraTransforms.size()) || !cameraTransforms[viewProjIndex] || (worldIndex >= drawData.worldTransforms.size())) {
                    continue;
                }

                const interop::float4x4 &world = drawData.worldTransforms[worldIndex];
                const float ox = world[3][0] - center[0], oz = world[3][2] - center[2];
                if ((ox * ox + oz * oz) > radiusSq) {
                    continue;
                }

                const float x = drawData.posFloats[v * 3 + 0], y = drawData.posFloats[v * 3 + 1], z = drawData.posFloats[v * 3 + 2];
                const float wx = x * world[0][0] + y * world[1][0] + z * world[2][0] + world[3][0];
                const float wy = x * world[0][1] + y * world[1][1] + z * world[2][1] + world[3][1];
                const float wz = x * world[0][2] + y * world[1][2] + z * world[2][2] + world[3][2];
                const float dx = wx - center[0], dz = wz - center[2];
                if ((dx * dx + dz * dz) > radiusSq) {
                    continue;
                }

                minY = std::min(minY, wy);
                maxY = std::max(maxY, wy);
                counted++;
            }

            vrHost->playerExtent(minY, maxY, counted);
        }
    }

    // A 2D call's extent in the frame (0..1, y down), when it can be found.
    static bool vrCallExtent(const DrawData &drawData, const Projection &proj, const GameCall &call, float frameWidth, float frameHeight, float &x0, float &y0, float &x1, float &y1) {
        if ((proj.type == Projection::Type::Rectangle) || (call.callDesc.otherMode.cycleType() == G_CYC_FILL)) {
            const FixedRect &r = call.callDesc.rect;
            x0 = float(r.left(false)) / frameWidth;
            x1 = float(r.right(false)) / frameWidth;
            y0 = float(r.top(false)) / frameHeight;
            y1 = float(r.bottom(false)) / frameHeight;
            return true;
        }

        if (proj.type != Projection::Type::Orthographic) {
            return false;
        }

        bool known = false;
        float minX = 1e30f, minY = 1e30f, maxX = -1e30f, maxY = -1e30f;
        const uint32_t start = call.meshDesc.faceIndicesStart;
        const uint32_t end = std::min(start + call.callDesc.triangleCount * 3, uint32_t(drawData.faceIndices.size()));
        for (uint32_t i = start; i < end; i++) {
            const uint32_t v = drawData.faceIndices[i];
            if ((v * 3 + 2 >= drawData.posFloats.size()) || (v >= drawData.worldIndices.size()) || (v >= drawData.viewProjIndices.size())) {
                continue;
            }

            const uint16_t wi = drawData.worldIndices[v], vpi = drawData.viewProjIndices[v];
            if ((wi >= drawData.worldTransforms.size()) || (vpi >= drawData.viewProjTransforms.size())) {
                continue;
            }

            const interop::float4x4 &world = drawData.worldTransforms[wi];
            const interop::float4x4 &vp = drawData.viewProjTransforms[vpi];
            const float px = drawData.posFloats[v * 3 + 0], py = drawData.posFloats[v * 3 + 1], pz = drawData.posFloats[v * 3 + 2];
            float w4[4], c4[4];
            for (int k = 0; k < 4; k++) {
                w4[k] = px * world[0][k] + py * world[1][k] + pz * world[2][k] + world[3][k];
            }

            for (int k = 0; k < 4; k++) {
                c4[k] = w4[0] * vp[0][k] + w4[1] * vp[1][k] + w4[2] * vp[2][k] + w4[3] * vp[3][k];
            }

            if (std::fabs(c4[3]) < 1e-6f) {
                continue;
            }

            const float nx = c4[0] / c4[3], ny = c4[1] / c4[3];
            minX = std::min(minX, nx);
            maxX = std::max(maxX, nx);
            minY = std::min(minY, ny);
            maxY = std::max(maxY, ny);
            known = true;
        }

        x0 = (minX + 1.0f) * 0.5f;
        x1 = (maxX + 1.0f) * 0.5f;
        y0 = (1.0f - maxY) * 0.5f;
        y1 = (1.0f - minY) * 0.5f;
        return known;
    }

    void WorkloadQueue::threadVrFindBackdrop(const Workload &workload, uint32_t mainColorAddress, const uint32_t cameraGroups[2]) {
        // 2D that covers most of the frame before the camera draws anything, with a world that uses
        // depth in front of it, is a picture behind that world. A menu over the whole frame has no
        // such world after it and stays as it is.
        vrBackdropPair = -1;
        vrBackdropDrawn = false;
        const DrawData &drawData = workload.drawData;
        const float frameHeight = (workload.viFbSize[1] > 0) ? float(workload.viFbSize[1]) : 240.0f;
        constexpr int GridWidth = 16, GridHeight = 12;
        bool covered[GridHeight][GridWidth] = {};
        float rect[4] = { 1.0f, 1.0f, 0.0f, 0.0f };
        std::vector<uint32_t> calls;
        int32_t lastPair = -1;
        bool behind = true, world = false;
        // Up and down, over the distance: 25 degrees or less is a long lens.
        bool camera = false, longLens = false;
        // A plain colour over a part of the frame: the sky seen through an opening, as GoldenEye does.
        bool patch = false;
        int32_t lastPatchPair = -1;
        FixedRect cameraScissor;
        for (uint32_t f = 0; (f < workload.fbPairCount) && !world; f++) {
            const FramebufferPair &fbPair = workload.fbPairs[f];
            if ((mainColorAddress == 0) || (fbPair.colorImage.address != mainColorAddress)) {
                continue;
            }

            const float frameWidth = (fbPair.colorImage.width > 0) ? float(fbPair.colorImage.width) : 320.0f;
            for (uint32_t p = 0; (p < fbPair.projectionCount) && !world; p++) {
                const Projection &proj = fbPair.projections[p];
                const bool fromCamera = ProjectionProcessor::isVrCamera(workload, fbPair, proj, mainColorAddress, cameraGroups);
                if (fromCamera && !camera && (proj.gameCallCount > 0) && (proj.transformsIndex < drawData.projTransforms.size())) {
                    const interop::float4x4 &lens = drawData.projTransforms[proj.transformsIndex];
                    camera = true;
                    cameraScissor = proj.scissorRect;
                    longLens = (std::fabs(lens[1][1]) * std::tan(12.5f * 3.14159265f / 180.0f) >= std::fabs(lens[2][3]));
                }
                for (uint32_t d = 0; (d < proj.gameCallCount) && !world; d++) {
                    const GameCall &call = proj.gameCalls[d];
                    const bool fill = (call.callDesc.otherMode.cycleType() == G_CYC_FILL);
                    const bool depth = !fill && (call.callDesc.otherMode.zCmp() || call.callDesc.otherMode.zUpd());
                    world = fromCamera && depth;
                    float r[4];
                    behind = behind && (fill || !call.callDesc.otherMode.zCmp()) && (call.callDesc.callIndex < vrCallClass.size()) && (call.callDesc.extendedType == DrawExtendedType::None) &&
                        vrCallExtent(drawData, proj, call, frameWidth, frameHeight, r[0], r[1], r[2], r[3]);
                    if (!behind) {
                        continue;
                    }

                    calls.emplace_back(call.callDesc.callIndex);
                    if (fill) {
                        patch = patch || ((vrCallClass[call.callDesc.callIndex] != VrCallBlanking) && (r[2] > r[0]) && (r[3] > r[1]) && (((r[2] - r[0]) < 0.9f) || ((r[3] - r[1]) < 0.9f)));
                        lastPatchPair = patch ? int32_t(f) : -1;
                        continue;
                    }

                    lastPair = int32_t(f);
                    const FixedRect &scissor = call.callDesc.scissorRect;
                    r[0] = std::max(r[0], float(scissor.left(false)) / frameWidth);
                    r[1] = std::max(r[1], float(scissor.top(false)) / frameHeight);
                    r[2] = std::min(r[2], float(scissor.right(false)) / frameWidth);
                    r[3] = std::min(r[3], float(scissor.bottom(false)) / frameHeight);
                    if ((r[0] >= r[2]) || (r[1] >= r[3])) {
                        continue;
                    }

                    for (int e = 0; e < 2; e++) {
                        rect[e] = std::min(rect[e], std::max(r[e], 0.0f));
                        rect[e + 2] = std::max(rect[e + 2], std::min(r[e + 2], 1.0f));
                    }

                    for (int y = 0; y < GridHeight; y++) {
                        for (int x = 0; x < GridWidth; x++) {
                            const float cx = (float(x) + 0.5f) / GridWidth, cy = (float(y) + 0.5f) / GridHeight;
                            covered[y][x] = covered[y][x] || ((cx >= r[0]) && (cx < r[2]) && (cy >= r[1]) && (cy < r[3]));
                        }
                    }
                }
            }
        }

        const int cells = int(std::count(&covered[0][0], &covered[0][0] + GridWidth * GridHeight, true));
        const bool backdrop = world && (lastPair >= 0) && (cells * 10 >= GridWidth * GridHeight * 6);
        if (longLens && (backdrop || !world)) {
            // Figures on a painted board, or on 2D layers without any depth: a flat picture, which an
            // eye would get as a stamp in the middle of its view.
            vrInfo.cameraProjections = 0;
        }

        if (!backdrop) {
            if (!world || !patch || cameraScissor.isNull()) {
                return;
            }

            const float frameWidth = float(workload.fbPairs[lastPatchPair].colorImage.width);
            rect[0] = std::max(float(cameraScissor.left(false)) / frameWidth, 0.0f);
            rect[1] = std::max(float(cameraScissor.top(false)) / frameHeight, 0.0f);
            rect[2] = std::min(float(cameraScissor.right(false)) / frameWidth, 1.0f);
            rect[3] = std::min(float(cameraScissor.bottom(false)) / frameHeight, 1.0f);
            lastPair = std::max(lastPair, lastPatchPair);
        }

        for (uint32_t callIndex : calls) {
            vrCallClass[callIndex] = VrCallBackdrop;
        }

        vrBackdropPair = lastPair;
        const uint32_t cameraWidth = workload.fbPairs[lastPair].colorImage.width;
        FixedRect window(int32_t(rect[0] * cameraWidth * 4.0f), int32_t(rect[1] * frameHeight * 4.0f), int32_t(rect[2] * cameraWidth * 4.0f), int32_t(rect[3] * frameHeight * 4.0f));
        if (!cameraScissor.isNull()) {
            window.merge(cameraScissor);
        }

        // An eye has no edges to keep to. On a panel the game's own border stays.
        vrBackdropWindow = (!vrFrame.flatPair && ProjectionProcessor::vrFillsFrame(window, drawData.vrFrame)) ? FixedRect() : window;
        std::copy_n(rect, 4, vrBackdropRect);
    }

    void WorkloadQueue::threadVrClassifyCalls(const Workload &workload, uint32_t mainColorAddress, const uint32_t cameraGroups[2]) {
        // Where each game call goes in VR. In the main color image, everything up to and
        // including the game camera stays in the eye passes (clears, backgrounds, the world), and
        // so do perspective draws after it. 2D draws after the camera are the HUD (sprites,
        // counters, text, the first person crosshair), except those that cover the frame
        // (underwater tint, fades, pause darkening) or are letterbox bars, which stay in the eyes.
        // Other framebuffers (offscreen effects) are drawn by the eye passes only.
        vrCallClass.assign(workload.gameCallCount, uint8_t(VrCallOffscreen));
        // Diagnostics: RT64_VR_LOG_HUD=1 lists the HUD's calls every 300th game frame.
        // RT64_VR_LOG_HUD=<period in game frames> (1 means the default, 300).
        static const uint64_t logHudPeriod = (getenv("RT64_VR_LOG_HUD") != nullptr) ? std::max<uint64_t>(1, strtoull(getenv("RT64_VR_LOG_HUD"), nullptr, 10)) : 0;
        vrLogHudCalls = (logHudPeriod > 0) && ((++vrClassifyCount % ((logHudPeriod == 1) ? 300 : logHudPeriod)) == 0);
        vrInfo.hudCalls = 0;
        // FNV-1a per part (call state, colours, textures, positions, texcoords, vertex colours,
        // world matrices), so a diagnostic can tell which part changed.
        uint64_t parts[7];
        for (uint64_t &part : parts) {
            part = 1469598103934665603ULL;
        }

        int partIndex = 0;
        auto hashBytes = [&parts, &partIndex](const void *data, size_t size) {
            const uint8_t *bytes = static_cast<const uint8_t *>(data);
            uint64_t &h = parts[partIndex];
            for (size_t i = 0; i < size; i++) {
                h = (h ^ bytes[i]) * 1099511628211ULL;
            }
        };
        vrInfo.cameraTop = 0.0f;
        vrInfo.cameraBottom = 1.0f;
        vrInfo.viewportTop = 0.0f;
        vrInfo.viewportBottom = 1.0f;
        const DrawData &drawData = workload.drawData;
        const float frameHeight = (workload.viFbSize[1] > 0) ? float(workload.viFbSize[1]) : 240.0f;
        // A Hud frame (a menu over held eye images) without the camera's groups: everything in the
        // main image is after the camera, and perspectives outside those groups are HUD (the
        // fallback would otherwise take them as the camera).
        uint32_t hostGroups[2] = {};
        const bool hudFrameWithoutCamera = (vrHost != nullptr) && (vrFrame.mode == VrFrame::Mode::Hud) && !vrInfo.cameraFromGroup;
        if (hudFrameWithoutCamera) {
            vrHost->cameraGroups(hostGroups[0], hostGroups[1]);
            cameraGroups = hostGroups;
        }

        bool seenCamera = hudFrameWithoutCamera;
        // Only when the camera is known by its group: otherwise every perspective projection is
        // taken as the camera.
        const bool perspectiveHudAllowed = (vrHost != nullptr) && (vrHost->perspectiveHudAfterCamera() || hudFrameWithoutCamera) && (cameraGroups[0] != 0);
        for (uint32_t f = 0; f < workload.fbPairCount; f++) {
            const FramebufferPair &fbPair = workload.fbPairs[f];
            const bool mainImage = (mainColorAddress != 0) && (fbPair.colorImage.address == mainColorAddress);
            const float frameWidth = (fbPair.colorImage.width > 0) ? float(fbPair.colorImage.width) : 320.0f;
            for (uint32_t p = 0; p < fbPair.projectionCount; p++) {
                const Projection &proj = fbPair.projections[p];
                const bool camera = mainImage && ProjectionProcessor::isVrCamera(workload, fbPair, proj, mainColorAddress, cameraGroups);
                if (camera && !seenCamera && !proj.scissorRect.isNull()) {
                    vrInfo.cameraTop = std::clamp(float(proj.scissorRect.top(false)) / frameHeight, 0.0f, 1.0f);
                    vrInfo.cameraBottom = std::clamp(float(proj.scissorRect.bottom(false)) / frameHeight, 0.0f, 1.0f);
                    if (proj.transformsIndex < workload.drawData.rspViewports.size()) {
                        // The viewport itself (unit ratios), not its clipping guard band.
                        const int16_t unitRatios[4] = { -1, -1, 1, 1 };
                        const FixedRect viewport = workload.drawData.rspViewports[proj.transformsIndex].rect(unitRatios);
                        if (!viewport.isNull() && (viewport.lry > viewport.uly)) {
                            vrInfo.viewportTop = float(viewport.top(false)) / frameHeight;
                            vrInfo.viewportBottom = float(viewport.bottom(false)) / frameHeight;
                        }
                    }
                }

                seenCamera = seenCamera || camera;
                for (uint32_t d = 0; d < proj.gameCallCount; d++) {
                    const GameCall &call = proj.gameCalls[d];
                    const uint32_t callIndex = call.callDesc.callIndex;
                    if (callIndex >= vrCallClass.size()) {
                        continue;
                    }

                    if (!mainImage) {
                        continue;
                    }

                    const bool ownView = (proj.type == Projection::Type::Perspective) && (proj.transformsIndex < drawData.vrOwnViews.size()) && (drawData.vrOwnViews[proj.transformsIndex] != 0);
                    const bool perspectiveHud = ownView || (perspectiveHudAllowed && !camera && (proj.type == Projection::Type::Perspective));
                    if (!seenCamera || ((proj.type == Projection::Type::Perspective) && !perspectiveHud) || (call.callDesc.extendedType != DrawExtendedType::None)) {
                        vrCallClass[callIndex] = VrCallEye;
                        continue;
                    }

                    float x0 = 0.0f, y0 = 0.0f, x1 = 0.0f, y1 = 0.0f;
                    const bool known = vrCallExtent(drawData, proj, call, frameWidth, frameHeight, x0, y0, x1, y1);
                    const bool fullWidth = known && (x0 <= 0.03f) && (x1 >= 0.97f);
                    const bool fullFrame = fullWidth && (y0 <= 0.03f) && (y1 >= 0.97f);
                    const bool bar = fullWidth && ((y1 - y0) < 0.35f) && ((y0 <= 0.03f) || (y1 >= 0.97f));
                    // A plain bar over nothing but the rim, either what the camera leaves out or along
                    // an edge of the frame: an eye sees the world there (DrawParams::vrOpenFrame).
                    const FixedRect &bars = call.callDesc.rect;
                    const FixedRect &frame = drawData.vrFrame;
                    constexpr int32_t Slack = 2 * 4;
                    const bool rim = seenCamera && (call.callDesc.otherMode.cycleType() == G_CYC_FILL) && !frame.isNull() &&
                        ((bars.lry <= frame.uly + Slack) || (bars.uly >= frame.lry - Slack) || (bars.lrx <= frame.ulx + Slack) || (bars.ulx >= frame.lrx - Slack) ||
                        (fullWidth && ((y1 <= 0.05f) || (y0 >= 0.95f))));
                    if (rim) {
                        vrCallClass[callIndex] = VrCallBlanking;
                    }
                    else if (fullFrame || bar) {
                        vrCallClass[callIndex] = VrCallEye;
                    }
                    else {
                        vrCallClass[callIndex] = VrCallHud;
                        vrInfo.hudCalls++;
                        if (vrLogHudCalls) {
                            printf("[vr] hud call %u: %s%s, extent %.3f %.3f - %.3f %.3f%s, %u triangles, combiner %08X %08X, othermode %08X %08X\n", callIndex,
                                (proj.type == Projection::Type::Rectangle) ? "rect" : ((proj.type == Projection::Type::Orthographic) ? "ortho" : "other"),
                                (call.callDesc.otherMode.cycleType() == G_CYC_FILL) ? " fill" : "", x0, y0, x1, y1, known ? "" : " (unknown)", call.callDesc.triangleCount,
                                call.callDesc.colorCombiner.L, call.callDesc.colorCombiner.H, call.callDesc.otherMode.L, call.callDesc.otherMode.H);
                            printf("[vr] hud call %u: rect %.2f %.2f - %.2f %.2f origins %u/%u aspect %u, scissor %.2f %.2f - %.2f %.2f origins %u/%u\n", callIndex,
                                call.callDesc.rect.ulx / 4.0f, call.callDesc.rect.uly / 4.0f, call.callDesc.rect.lrx / 4.0f, call.callDesc.rect.lry / 4.0f,
                                call.callDesc.rectLeftOrigin, call.callDesc.rectRightOrigin, call.callDesc.rectAspect,
                                call.callDesc.scissorRect.ulx / 4.0f, call.callDesc.scissorRect.uly / 4.0f, call.callDesc.scissorRect.lrx / 4.0f, call.callDesc.scissorRect.lry / 4.0f,
                                call.callDesc.scissorLeftOrigin, call.callDesc.scissorRightOrigin);
                        }

                        // The signature: the call's state, its textures and its vertices.
                        const DrawCall &desc = call.callDesc;
                        partIndex = 0;
                        hashBytes(&desc.triangleCount, sizeof(desc.triangleCount));
                        hashBytes(&desc.rect, sizeof(desc.rect));
                        hashBytes(&desc.fillColor, sizeof(desc.fillColor));
                        hashBytes(&desc.otherMode, sizeof(desc.otherMode));
                        hashBytes(&desc.colorCombiner, sizeof(desc.colorCombiner));
                        partIndex = 1;
                        hashBytes(&desc.rdpParams, sizeof(desc.rdpParams));
                        partIndex = 2;

                        for (uint32_t t = 0; t < desc.tileCount; t++) {
                            if (desc.tileIndex + t < drawData.callTiles.size()) {
                                const DrawCallTile &tile = drawData.callTiles[desc.tileIndex + t];
                                hashBytes(&tile.tmemHashOrID, sizeof(tile.tmemHashOrID));
                                hashBytes(&tile.minTexcoord, sizeof(tile.minTexcoord));
                                hashBytes(&tile.maxTexcoord, sizeof(tile.maxTexcoord));
                            }
                        }

                        if ((proj.type == Projection::Type::Orthographic) || perspectiveHud) {
                            const uint32_t start = call.meshDesc.faceIndicesStart;
                            const uint32_t end = std::min(start + desc.triangleCount * 3, uint32_t(drawData.faceIndices.size()));
                            for (uint32_t i = start; i < end; i++) {
                                const uint32_t v = drawData.faceIndices[i];
                                partIndex = 3;
                                if (v * 3 + 2 < drawData.posFloats.size()) {
                                    hashBytes(&drawData.posFloats[v * 3], sizeof(float) * 3);
                                }

                                partIndex = 4;
                                if (v * 2 + 1 < drawData.tcFloats.size()) {
                                    hashBytes(&drawData.tcFloats[v * 2], sizeof(float) * 2);
                                }

                                partIndex = 5;
                                if (v * 4 + 3 < drawData.normColBytes.size()) {
                                    hashBytes(&drawData.normColBytes[v * 4], 4);
                                }

                                partIndex = 6;
                                if ((v < drawData.worldIndices.size()) && (drawData.worldIndices[v] < drawData.worldTransforms.size())) {
                                    hashBytes(&drawData.worldTransforms[drawData.worldIndices[v]], sizeof(interop::float4x4));
                                }
                            }
                        }
                    }
                }
            }
        }

        uint64_t signature = 1469598103934665603ULL;
        vrInfo.hudChangedParts = 0;
        for (int i = 0; i < 7; i++) {
            signature = (signature ^ parts[i]) * 1099511628211ULL;
            if (parts[i] != vrHudParts[i]) {
                vrInfo.hudChangedParts |= (1U << i);
            }

            vrHudParts[i] = parts[i];
        }

        vrInfo.hudSignature = signature;
        if (vrLogHudCalls) {
            vrLogHudCalls = false;
            fflush(stdout);
        }

        threadVrFindBackdrop(workload, mainColorAddress, cameraGroups);
        threadVrLogProjections(workload, mainColorAddress, cameraGroups);
    }

    void WorkloadQueue::threadVrLogProjections(const Workload &workload, uint32_t mainColorAddress, const uint32_t cameraGroups[2]) {
        // Diagnostics: RT64_VR_LOG_PROJECTIONS=<period in game frames> (1 means 300) lists every
        // projection of a game frame in draw order: its framebuffer, type, matrix group, whether
        // the eye passes give it the eye camera, where its calls go (eye, HUD, offscreen) and the
        // game's view (position and forward, from the view matrix) and vertical FOV.
        static const uint64_t period = (getenv("RT64_VR_LOG_PROJECTIONS") != nullptr) ? std::max<uint64_t>(1, strtoull(getenv("RT64_VR_LOG_PROJECTIONS"), nullptr, 10)) : 0;
        static uint64_t count = 0;
        if ((period == 0) || ((++count % ((period == 1) ? 300 : period)) != 0)) {
            return;
        }

        const DrawData &drawData = workload.drawData;
        printf("[vr-proj] game frame: main %08X, camera groups %08X %08X (%s), %u projection(s) as camera\n", mainColorAddress, cameraGroups[0], cameraGroups[1],
            vrInfo.cameraFromGroup ? "by group" : "any perspective", vrInfo.cameraProjections);
        for (uint32_t f = 0; f < workload.fbPairCount; f++) {
            const FramebufferPair &fbPair = workload.fbPairs[f];
            const bool mainImage = (mainColorAddress != 0) && (fbPair.colorImage.address == mainColorAddress);
            for (uint32_t p = 0; p < fbPair.projectionCount; p++) {
                const Projection &proj = fbPair.projections[p];
                const char *type = (proj.type == Projection::Type::Perspective) ? "persp" : ((proj.type == Projection::Type::Orthographic) ? "ortho" : "rect");
                uint32_t group = 0;
                if (proj.transformsIndex < drawData.viewProjTransformGroups.size()) {
                    const uint32_t groupIndex = drawData.viewProjTransformGroups[proj.transformsIndex];
                    if (groupIndex < drawData.transformGroups.size()) {
                        group = drawData.transformGroups[groupIndex].matrixId;
                    }
                }

                const bool camera = ProjectionProcessor::isVrCamera(workload, fbPair, proj, mainColorAddress, cameraGroups);
                uint32_t eyeCalls = 0, hudCalls = 0, otherCalls = 0, triangles = 0;
                for (uint32_t d = 0; d < proj.gameCallCount; d++) {
                    const uint32_t callIndex = proj.gameCalls[d].callDesc.callIndex;
                    triangles += proj.gameCalls[d].callDesc.triangleCount;
                    const uint8_t cls = (callIndex < vrCallClass.size()) ? vrCallClass[callIndex] : uint8_t(VrCallOffscreen);
                    if (cls == VrCallEye) eyeCalls++;
                    else if (cls == VrCallHud) hudCalls++;
                    else otherCalls++;
                }

                // The distance range of the projection's vertices from its camera (game units).
                float minDist = 1e30f, maxDist = 0.0f;
                if ((proj.type == Projection::Type::Perspective) && (proj.transformsIndex < drawData.viewTransforms.size())) {
                    const interop::float4x4 &view = drawData.viewTransforms[proj.transformsIndex];
                    for (uint32_t d = 0; d < proj.gameCallCount; d++) {
                        const GameCall &call = proj.gameCalls[d];
                        const uint32_t start = call.meshDesc.faceIndicesStart;
                        const uint32_t end = std::min(start + call.callDesc.triangleCount * 3, uint32_t(drawData.faceIndices.size()));
                        for (uint32_t i = start; i < end; i++) {
                            const uint32_t v = drawData.faceIndices[i];
                            if ((v * 3 + 2 >= drawData.posFloats.size()) || (v >= drawData.worldIndices.size()) || (drawData.worldIndices[v] >= drawData.worldTransforms.size())) {
                                continue;
                            }

                            const interop::float4x4 &world = drawData.worldTransforms[drawData.worldIndices[v]];
                            const float px = drawData.posFloats[v * 3 + 0], py = drawData.posFloats[v * 3 + 1], pz = drawData.posFloats[v * 3 + 2];
                            float w4[3], c4[3];
                            for (int k = 0; k < 3; k++) {
                                w4[k] = px * world[0][k] + py * world[1][k] + pz * world[2][k] + world[3][k];
                            }

                            for (int k = 0; k < 3; k++) {
                                c4[k] = w4[0] * view[0][k] + w4[1] * view[1][k] + w4[2] * view[2][k] + view[3][k];
                            }

                            const float dist = std::sqrt(c4[0] * c4[0] + c4[1] * c4[1] + c4[2] * c4[2]);
                            minDist = std::min(minDist, dist);
                            maxDist = std::max(maxDist, dist);
                        }
                    }
                }

                char viewText[220] = "";
                if ((proj.type != Projection::Type::Rectangle) && (proj.transformsIndex < drawData.viewTransforms.size())) {
                    const hlslpp::float4x4 cameraWorld = hlslpp::inverse(drawData.viewTransforms[proj.transformsIndex]);
                    const interop::float4x4 &pm = drawData.projTransforms[proj.transformsIndex];
                    const float fovY = (std::fabs(pm[1][1]) > 1e-6f) ? (2.0f * std::atan(1.0f / std::fabs(pm[1][1])) * 57.2957795f) : 0.0f;
                    snprintf(viewText, sizeof(viewText), " pos %.1f %.1f %.1f fwd %.3f %.3f %.3f fovy %.1f dist %.0f-%.0f",
                        float(cameraWorld[3][0]), float(cameraWorld[3][1]), float(cameraWorld[3][2]), -float(cameraWorld[2][0]), -float(cameraWorld[2][1]), -float(cameraWorld[2][2]), fovY,
                        (maxDist > 0.0f) ? minDist : 0.0f, maxDist);
                }

                printf("[vr-proj]  fb %u %08X%s w %u proj %u %s group %08X scissor %d %d - %d %d%s, calls %u (%u tris): eye %u hud %u off %u%s\n", f, fbPair.colorImage.address,
                    mainImage ? " (main)" : "", fbPair.colorImage.width, p, type, group, proj.scissorRect.left(false), proj.scissorRect.top(false), proj.scissorRect.right(false), proj.scissorRect.bottom(false),
                    camera ? ", EYE CAMERA" : "", proj.gameCallCount, triangles, eyeCalls, hudCalls, otherCalls, viewText);
            }
        }

        fflush(stdout);
    }

    void WorkloadQueue::renderThreadLoopVR() {
        Thread::setCurrentThreadName("RT64 Workload VR");

        // The host's display frames pace this loop. Each frame takes at most one new workload
        // without blocking and consumes it once (configuration, game frame advance, matching);
        // the eye passes then replay the held pair of game frames once per eye at the weight the
        // host's display-time scheduler gives. Without eye passes, each new workload is rendered
        // once, flat, as RT64 would at the original rate.
        WorkloadConfiguration workloadConfig;
        int heldCursor = -1;
        RenderTargetKey interpolationTargetKey;
        int32_t interpolationTargetFbPairIndex = -1;
        bool velocityUploaderUsed = false;
        bool tileInterpolationUsed = false;
        bool lookAtInterpolationUsed = false;
        float deltaTimeMs = 1.0f / 30.0f;
        VrFrame::Mode configuredMode = VrFrame::Mode::None;
        uint32_t configuredEyeWidth = 0;
        uint32_t configuredEyeHeight = 0;
        uint32_t configuredFlatHeight = 0;
        while (threadsRunning) {
            if (vrFrame.mode == VrFrame::Mode::Flat) {
                // Nothing follows the head: wait for a workload, not for the display.
                std::unique_lock<std::mutex> cursorLock(cursorMutex);
                cursorCondition.wait_for(cursorLock, std::chrono::milliseconds(5), [&]() {
                    return (writeCursor != threadCursor) || !threadsRunning;
                });
            }

            vrFrame = vrHost->beginFrame();
            threadVrFinishSubmission();
            const bool displayFrame = (vrFrame.mode != VrFrame::Mode::None);
            if (displayFrame && vrEyeSlotRing.enabled()) {
                vrEyeSlotRing.beginFrame();
            }
            threadVrPollEyeSlots();

            // Take the next workload if it is complete and its present event has been processed.
            const auto takeWorkload = [this]() {
                int cursor = -1;
                {
                    const std::scoped_lock lock(cursorMutex);
                    if (writeCursor != threadCursor) {
                        cursor = threadCursor;
                    }
                }

                if (cursor >= 0) {
                    uint64_t presentQueueId;
                    {
                        const std::scoped_lock lock(ext.presentQueue->presentIdMutex);
                        presentQueueId = ext.presentQueue->presentId;
                    }

                    if (workloads[cursor].presentId > presentQueueId) {
                        cursor = -1;
                    }
                    else {
                        const std::scoped_lock lock(cursorMutex);
                        threadCursor = (threadCursor + 1) % workloads.size();
                    }
                }

                return cursor;
            };

            int cursor = takeWorkload();

            if (!threadsRunning) {
                if (displayFrame) {
                    vrHost->endFrame();
                }

                break;
            }

            if (!displayFrame && (cursor < 0)) {
                std::unique_lock<std::mutex> cursorLock(cursorMutex);
                cursorCondition.wait_for(cursorLock, std::chrono::milliseconds(2));
                continue;
            }

            {
                std::unique_lock<std::mutex> threadLock(threadMutex);
                workloadProfiler.start();
                const bool modeChanged = (vrFrame.mode != configuredMode) || (vrFrame.eyeWidth != configuredEyeWidth) || (vrFrame.eyeHeight != configuredEyeHeight) || (vrFrame.flatHeight != configuredFlatHeight);
                if (modeChanged) {
                    threadVrDrainEyeSlots();
                }
                // The present queue's frame counters, as for a workload with one display frame.
                const auto countFrame = [this](const Workload &workload) {
                    const bool useDifferentCounters = (lastPresentId != workload.presentId);
                    if (useDifferentCounters) {
                        ext.sharedResources->interpolatedFramesIndex = ext.sharedResources->interpolatedFramesIndex ^ 1;
                        lastPresentId = workload.presentId;
                    }

                    std::scoped_lock<std::mutex> interpolatedLock(ext.sharedResources->interpolatedMutex);
                    InterpolatedFrameCounters &curFrameCounters = ext.sharedResources->interpolatedFrames[ext.sharedResources->interpolatedFramesIndex];
                    curFrameCounters.skipped = false;
                    curFrameCounters.presented = 0;
                    curFrameCounters.available = 0;
                    curFrameCounters.count = 1;
                };

                // Between two frames of a scene that the eyes are drawn from: once, into the game's own images.
                while ((cursor >= 0) && (heldCursor >= 0) && (vrFrame.mode == VrFrame::Mode::Stereo) && !modeChanged && !interpolationTargetKey.isEmpty()) {
                    Workload &workload = workloads[cursor];
                    RenderTargetKey targetKey;
                    int32_t targetFbPairIndex = -1;
                    threadDetectInterpolationTarget(workload, targetKey, targetFbPairIndex);
                    if (!threadVrIsAside(workload, targetKey)) {
                        break;
                    }

                    threadVrDrainEyeSlots();
                    uint32_t workloadIndex = cursor;
                    vrAsideFrame.set(*this, &workloadIndex, 1);
                    countFrame(workload);
                    threadVrTrackClears(workload, 0, true);
                    workload.drawData.vrSkyTransforms.clear();
                    workload.drawData.vrFlatSkyTransforms.clear();
                    threadRenderFrame(vrAsideFrame, vrAsideFrame, workloadConfig, workload.debuggerRenderer, workload.debuggerCamera, 1.0f, 0.0f, deltaTimeMs,
                        targetKey, targetFbPairIndex, nullptr, 0, false, false, false, false);
                    threadAdvanceWorkloadId(workload.workloadId);
                    threadConfigurationValidate();
                    vrAsides++;
                    threadVrMoveBarrier(heldCursor);
                    cursor = takeWorkload();
                }

                const int configCursor = (cursor >= 0) ? cursor : heldCursor;
                if ((configCursor >= 0) && ((cursor >= 0) || modeChanged)) {
                    threadConfigurationUpdate(workloads[configCursor].viFbSize, workloadConfig);
                    configuredMode = vrFrame.mode;
                    configuredEyeWidth = vrFrame.eyeWidth;
                    configuredEyeHeight = vrFrame.eyeHeight;
                    configuredFlatHeight = vrFrame.flatHeight;
                }

                const bool newWorkload = (cursor >= 0);
                if (newWorkload) {
                    Workload &workload = workloads[cursor];
                    prevFrameIndex = curFrameIndex;
                    curFrameIndex = (curFrameIndex + 1) % gameFrames.size();
                    GameFrame &curFrame = gameFrames[curFrameIndex];
                    const GameFrame &prevFrame = gameFrames[prevFrameIndex];
                    uint32_t workloadIndex = cursor;
                    curFrame.set(*this, &workloadIndex, 1);

                    interpolationTargetKey = RenderTargetKey();
                    interpolationTargetFbPairIndex = -1;
                    threadDetectInterpolationTarget(workload, interpolationTargetKey, interpolationTargetFbPairIndex);

                    // Matching always runs: every display frame interpolates.
                    velocityUploaderUsed = false;
                    tileInterpolationUsed = false;
                    lookAtInterpolationUsed = false;
                    matchingProfiler.reset();
                    matchingProfiler.start();
                    curFrame.match(ext.workloadGraphicsWorker, *this, prevFrame, ext.workloadVelocityUploader, velocityUploaderUsed, tileInterpolationUsed, lookAtInterpolationUsed);
                    matchingProfiler.end();
                    matchingProfiler.log();

                    deltaTimeMs = (workload.viOriginalRate > 0) ? (1.0f / float(workload.viOriginalRate)) : (1.0f / 30.0f);
                    ext.sharedResources->viOriginalRate = workload.viOriginalRate;

                    countFrame(workload);
                    const bool aside = threadVrIsAside(workload, interpolationTargetKey);
                    vrInfo = VrWorkloadInfo();
                    vrInfo.viOriginalRate = workload.viOriginalRate;
                    vrInfo.viWidth = workload.viFbSize[0];
                    vrInfo.viHeight = workload.viFbSize[1];
                    workload.drawData.vrFlatSkyTransforms.clear();
                    threadVrFindOwnViews(workload, interpolationTargetKey.isEmpty() ? 0 : interpolationTargetKey.address);
                    threadVrClassifyCamera(workload, interpolationTargetKey.isEmpty() ? 0 : interpolationTargetKey.address);
                    // Held for as long as this workload is drawn.
                    workload.drawData.vrSkyTransforms.clear();
                    if (vrFrame.flatPair) {
                        threadVrFindSky(workload);
                        vrInfo.nearDistance = threadVrNearDistance(workload);
                    }

                    threadVrTrackClears(workload, interpolationTargetKey.isEmpty() ? 0 : interpolationTargetKey.address, aside);
                    if (aside) {
                        vrAsides++;
                    }
                    else {
                        vrAsides = 0;
                        // An eye would only get the last part of such a frame.
                        if (threadVrIsSplit(workload, interpolationTargetKey.isEmpty() ? 0 : interpolationTargetKey.address) && !vrFrame.flatPair) {
                            vrInfo.cameraProjections = 0;
                        }

                        if (!vrFrame.flatPair && threadVrIsStill(workload, interpolationTargetKey)) {
                            vrInfo.cameraProjections = 0;
                        }

                        vrSceneCameras = vrInfo.cameraProjections;
                    }

                    // Without a pair the host goes by the scene: this isn't the one to tell it that there is
                    // no camera.
                    if (!aside || vrFrame.flatPair) {
                        vrHost->workloadArrived(vrInfo);
                    }

                    heldCursor = cursor;
                }

                if (heldCursor >= 0) {
                    Workload &workload = workloads[heldCursor];
                    GameFrame &curFrame = gameFrames[curFrameIndex];
                    const GameFrame &prevFrame = gameFrames[prevFrameIndex];
                    const bool stereo = (vrFrame.mode == VrFrame::Mode::Stereo) && !interpolationTargetKey.isEmpty() && (vrFrame.eyeWidth > 0);
                    const bool flatPair = newWorkload && (vrFrame.mode == VrFrame::Mode::Flat) && vrFrame.flatPair && !interpolationTargetKey.isEmpty();
                    if (newWorkload && !vrFrame.flatPair) {
                        threadVrForgetRightImages();
                    }
                    else if (newWorkload) {
                        // Some games draw a frame in several workloads, and some of those draw nothing.
                        threadVrForgetRightImages(&workload, flatPair ? interpolationTargetKey.address : 0);
                    }

                    if (newWorkload && stereo) {
                        workload.drawData.vrSkyTransforms.clear();
                        threadVrFindSky(workload);
                        threadVrFindFlatSky(workload);
                    }

                    if (stereo) {
                        const bool useEyeSlots = vrEyeSlotRing.enabled() && !workloadConfig.raytracingEnabled;
                        if (!useEyeSlots) {
                            threadVrDrainEyeSlots();
                        }
                        float curFrameWeight = 1.0f;
                        float prevFrameWeight = 0.0f;
                        vrHost->frameWeights(curFrameWeight, prevFrameWeight);
                        if (vrRightEyeTarget == nullptr) {
                            vrRightEyeTarget = std::make_unique<RenderTarget>(interpolationTargetKey.address, Framebuffer::Type::Color, RenderMultisampling(), ext.sharedResources->renderTargetManager.usesHDR);
                        }

                        // The HUD, once per game frame: the left eye's pass also draws the HUD's 2D
                        // calls into a black and a white image and solves them into the host's HUD
                        // image (rt64_vr.h, hudAcquire).
                        vrHudFramebuffer = nullptr;
                        if (newWorkload) {
                            RenderFramebuffer *hudFramebuffer = vrHost->hudAcquire(vrInfo.hudCalls, vrInfo.hudSignature, &vrHudWidth, &vrHudHeight);
                            if ((hudFramebuffer != nullptr) && (vrHudSolver == nullptr) && !vrHudSolverFailed) {
                                vrHudSolver = std::make_unique<VrHudSolver>();
                                if (!vrHudSolver->setup(ext.device)) {
                                    vrHudSolver.reset();
                                    vrHudSolverFailed = true;
                                }
                            }

                            if ((hudFramebuffer != nullptr) && (vrHudSolver != nullptr)) {
                                for (uint32_t h = 0; h < 2; h++) {
                                    if (vrHudTarget[h] == nullptr) {
                                        vrHudTarget[h] = std::make_unique<RenderTarget>(interpolationTargetKey.address, Framebuffer::Type::Color, RenderMultisampling(), ext.sharedResources->renderTargetManager.usesHDR);
                                    }
                                }

                                vrHudFramebuffer = hudFramebuffer;
                            }
                        }

                        // The left eye renders into the main color image itself, so later frames that
                        // read it (and the flat output) see a coherent image; the right eye into its
                        // own target.
                        // RT64_VR_EYE_ORDER=swap renders the right eye first (diagnostics).
                        static const bool swapEyes = (getenv("RT64_VR_EYE_ORDER") != nullptr) && (strcmp(getenv("RT64_VR_EYE_ORDER"), "swap") == 0);
                        std::unique_lock<std::mutex> eyePairManagerLock(ext.sharedResources->workloadMutex, std::defer_lock);
                        if (useEyeSlots) {
                            // Finish matching's CPU velocity copy before swapping its buffer pairs.
                            ext.workloadVelocityUploader->wait();
                            // A present operation must not acquire the manager between L and R
                            // and turn its resource wait into a wait on the current left eye.
                            eyePairManagerLock.lock();
                        }
                        for (uint32_t pass = 0; pass < 2; pass++) {
                            const uint32_t eye = swapEyes ? (1 - pass) : pass;
                            ElapsedTimer eyeTimer;
                            vrEye = int32_t(eye);
                            vrPass = VrPass::Eye;
                            // RT64_VR_RIGHT_TARGET=main: the right eye also renders into the main color image (diagnostics).
                            static const bool rightInMain = (getenv("RT64_VR_RIGHT_TARGET") != nullptr) && (strcmp(getenv("RT64_VR_RIGHT_TARGET"), "main") == 0);
                            RenderTarget *overrideTarget = ((eye == 1) && !rightInMain) ? vrRightEyeTarget.get() : nullptr;
                            const uint32_t overrideModifier = ((eye == 1) && !rightInMain) ? 0x7E1 : 0;
                            vrLastEyeStats = VrEyeStats();
                            const uint32_t slotIndex = useEyeSlots ? vrEyeSlotRing.current(pass) : 0;
                            if (useEyeSlots) {
                                vrLastEyeStats.slotWaitMs = threadVrRetireEyeSlot(slotIndex, true);
                                vrLastEyeStats.frameSlots = vrEyeSlotRing.frameSlots;
                                vrLastEyeStats.recordingSlot = slotIndex;
                                vrLastEyeStats.frameSerial = vrEyeSlotRing.frame;
                                threadVrSwapEyeSlot(slotIndex, workload);
                                vrHost->eyeRecordingSlot(slotIndex);
                            }
                            GetVrDrawStats() = VrDrawStats();
                            {
                                static const bool logDraws = (getenv("RT64_VR_LOG_DRAWS") != nullptr);
                                static uint64_t logDrawFrames = 0;
                                GetVrDrawStats().logDraws = logDraws && (eye == 1) && (((logDrawFrames++) % 1800) == 900);
                                if (GetVrDrawStats().logDraws) {
                                    fprintf(stdout, "[vr-draw] right eye pass, %ux%u\n", vrFrame.eyeWidth, vrFrame.eyeHeight);
                                }
                            }
                            plume::GetVulkanPassStats() = plume::VulkanPassStats();
                            static const bool deferWait = (getenv("RT64_VR_DEFER_WAIT") == nullptr) || (getenv("RT64_VR_DEFER_WAIT")[0] != '0');
                            vrDeferSubmission = deferWait && (pass == 1);
                            threadRenderFrame(curFrame, prevFrame, workloadConfig, workload.debuggerRenderer, workload.debuggerCamera, curFrameWeight, prevFrameWeight, deltaTimeMs,
                                interpolationTargetKey, interpolationTargetFbPairIndex, overrideTarget, overrideModifier, useEyeSlots ? false : velocityUploaderUsed, useEyeSlots, tileInterpolationUsed, lookAtInterpolationUsed);
                            const bool deferred = vrDeferSubmission && vrPendingFinish;
                            vrDeferSubmission = false;
                            vrEye = -1;
                            vrPass = VrPass::None;
                            {
                                VrEyeStats &st = vrLastEyeStats;
                                const VrDrawStats &ds = GetVrDrawStats();
                                const plume::VulkanPassStats &ps = plume::GetVulkanPassStats();
                                st.cpuMs = eyeTimer.elapsedMicroseconds() / 1000.0;
                                st.renderPasses = uint32_t(ps.begins);
                                st.passMpx = double(ps.pixels) / 1e6;
                                st.draws = ds.draws;
                                st.uberDraws = ds.uberDraws;
                                st.decalDraws = ds.decalDraws;
                                st.depthSwitches = ds.depthReads + ds.depthWrites;
                                st.testZ = ds.testZ;
                                st.clears = ds.clears;
                                if (useEyeSlots) {
                                    vrEyeSlots[slotIndex]->stats = st;
                                    vrEyeSlots[slotIndex]->workloadIndex = uint32_t(heldCursor);
                                    threadVrSwapEyeSlot(slotIndex, workload);
                                    vrHost->eyeRecordingSlot(UINT32_MAX);
                                }
                                else if (deferred) {
                                    vrPendingStats = st;
                                    vrPendingEye = int32_t(eye);
                                }
                                else {
                                    vrHost->eyeDone(eye, st);
                                }
                            }
                            if ((eye == 0) && (vrHudFramebuffer != nullptr)) {
                                vrHudFramebuffer = nullptr;
                                vrHost->hudRecorded(0.0, 0.0);
                            }
                            if (newWorkload && (pass == 0)) {
                                threadAdvanceWorkloadId(workload.workloadId);
                            }
                        }

                    }
                    else if (flatPair) {
                        threadVrDrainEyeSlots();
                        // The whole frame with its 2D for each eye: the left one into the game's own
                        // framebuffer, as without a pair, the right one into an image that goes with
                        // it. The present thread sees both or neither.
                        const std::scoped_lock pairLock(ext.sharedResources->workloadMutex);
                        vrManagerLocked = true;
                        const uint64_t rightKey = interpolationTargetKey.hash();
                        if ((vrRightImages.find(rightKey) == vrRightImages.end()) && (vrRightImages.size() >= VrRightImagesMax)) {
                            // A game that moves its framebuffers about: nothing on the GPU uses these.
                            for (auto &it : vrRightImages) {
                                renderFramebufferManager->destroyAllWithRenderTarget(it.second.target.get());
                            }

                            vrRightImages.clear();
                        }

                        VrRightImage &right = vrRightImages[rightKey];
                        if (right.target == nullptr) {
                            right.target = std::make_unique<RenderTarget>(interpolationTargetKey.address, Framebuffer::Type::Color, RenderMultisampling(), ext.sharedResources->renderTargetManager.usesHDR);
                        }

                        for (uint32_t eye = 0; eye < 2; eye++) {
                            vrEye = int32_t(eye);
                            threadRenderFrame(curFrame, prevFrame, workloadConfig, workload.debuggerRenderer, workload.debuggerCamera, 1.0f, 0.0f, deltaTimeMs,
                                interpolationTargetKey, interpolationTargetFbPairIndex, (eye == 1) ? right.target.get() : nullptr, (eye == 1) ? 0x7E4 : 0,
                                velocityUploaderUsed, false, tileInterpolationUsed, lookAtInterpolationUsed);
                        }

                        vrEye = -1;
                        right.address = interpolationTargetKey.address;
                        right.drawn = true;
                        vrManagerLocked = false;
                        threadAdvanceWorkloadId(workload.workloadId);
                    }
                    else if (newWorkload) {
                        threadVrDrainEyeSlots();
                        // A Hud frame: the HUD's calls also go into the black and white HUD images,
                        // solved into the host's HUD image (as in the left eye's pass).
                        const bool hudFrame = (vrFrame.mode == VrFrame::Mode::Hud) && !interpolationTargetKey.isEmpty() && (vrFrame.eyeWidth > 0);
                        vrHudFramebuffer = nullptr;
                        if (hudFrame) {
                            RenderFramebuffer *hudFramebuffer = vrHost->hudAcquire(vrInfo.hudCalls, vrInfo.hudSignature, &vrHudWidth, &vrHudHeight);
                            if ((hudFramebuffer != nullptr) && (vrHudSolver == nullptr) && !vrHudSolverFailed) {
                                vrHudSolver = std::make_unique<VrHudSolver>();
                                if (!vrHudSolver->setup(ext.device)) {
                                    vrHudSolver.reset();
                                    vrHudSolverFailed = true;
                                }
                            }

                            if ((hudFramebuffer != nullptr) && (vrHudSolver != nullptr)) {
                                for (uint32_t h = 0; h < 2; h++) {
                                    if (vrHudTarget[h] == nullptr) {
                                        vrHudTarget[h] = std::make_unique<RenderTarget>(interpolationTargetKey.address, Framebuffer::Type::Color, RenderMultisampling(), ext.sharedResources->renderTargetManager.usesHDR);
                                    }
                                }

                                vrHudFramebuffer = hudFramebuffer;
                                vrHudOnlyPass = true;
                                vrPass = VrPass::Eye;
                            }
                        }

                        threadRenderFrame(curFrame, prevFrame, workloadConfig, workload.debuggerRenderer, workload.debuggerCamera, 1.0f, 0.0f, deltaTimeMs,
                            interpolationTargetKey, interpolationTargetFbPairIndex, nullptr, 0, velocityUploaderUsed, false, tileInterpolationUsed, lookAtInterpolationUsed);
                        if (vrHudOnlyPass) {
                            vrHudOnlyPass = false;
                            vrPass = VrPass::None;
                            vrHudFramebuffer = nullptr;
                            vrHost->hudRecorded(0.0, 0.0);
                        }

                        threadAdvanceWorkloadId(workload.workloadId);
                    }

                    if (newWorkload) {
                        threadConfigurationValidate();

                        // Only framebuffer-change textures remain workload-owned. Before the
                        // producer is allowed to recycle an older workload, finish any slot
                        // still sampling its changes. Ordinary geometry inputs were duplicated.
                        int releasedCursor;
                        {
                            std::scoped_lock<std::mutex> cursorLock(cursorMutex);
                            releasedCursor = barrierCursor;
                        }
                        const int size = int(workloads.size());
                        const int released = (heldCursor + WORKLOAD_QUEUE_AHEAD - 1 + int(vrAsides) - releasedCursor + size) % size;
                        for (uint32_t s = 0; s < vrEyeSlotRing.size(); ++s) {
                            if (vrEyeSlotRing.submissions[s].pending && (((int(vrEyeSlots[s]->workloadIndex) - releasedCursor + size) % size) < released)) {
                                threadVrRetireEyeSlot(s, true);
                            }
                        }

                        // Keep the previous game frame's workload (and this one) from being
                        // overwritten while the pair is held.
                        threadVrMoveBarrier(heldCursor);
                    }
                }

                workloadProfiler.end();
                workloadProfiler.log();
                workloadProfiler.reset();
            }

            if (displayFrame) {
                vrHost->endFrame();
            }
        }

        threadVrFinishSubmission();
        threadVrDrainEyeSlots();
        ext.workloadGraphicsWorker->beforeResourceReset = {};
        vrHost->threadExit();
    }
#endif

    void WorkloadQueue::idleThreadLoop() {
        // Beware traveler as you enter the zone of dirty driver hacks. Given N64 games are not exactly a demanding thing to render
        // nowadays for modern GPUs and due to how the plugin's cooperative multiqueue system works, it's sometimes just not possible
        // to keep the GPU busy at all times. It is often the case that the GPU might've already rendered all the frames it needed to
        // generate before the screen update event from the emulator even arrives on time.
        // 
        // Under this situation, some drivers are a bit too trigger-happy to downclock the GPU and lower the power consumption, eventually
        // resulting in very low power states that cause unwanted frametime spikes that can no longer reach the target framerate. This
        // results in visible judder during gameplay.
        //
        // This thread will take care of sending some GPU work that does nothing useful while the GPU is not actually busy generating
        // new frames. The waiting interval is close to the minimum resolution the OS provides and big enough to not cause any significant
        // delays or unwanted power consumption: it's just enough to keep the driver from downclocking to a power state level that is
        // usually intended for 2D work or video playback.
        //
        // This workaround is not required if the driver is configured to be at the "Max Performance" power state.

        Thread::setCurrentThreadName("RT64 Idle");

        const ShaderRecord &idle = ext.shaderLibrary->idle;
        RenderCommandList *commandList = ext.workloadGraphicsWorker->commandList.get();
        while (threadsRunning) {
            {
                std::unique_lock<std::mutex> idleLock(idleMutex);
                idleCondition.wait(idleLock, [&]() {
                    return idleActive || !threadsRunning;
                });
            }

            if (threadsRunning) {
                if (workerMutex.try_lock()) {
                    commandList->begin();
                    commandList->setPipeline(idle.pipeline.get());
                    commandList->setComputePipelineLayout(idle.pipelineLayout.get());
                    commandList->dispatch(1, 1, 1);
                    commandList->end();
                    ext.workloadGraphicsWorker->execute();
                    ext.workloadGraphicsWorker->wait();
                    workerMutex.unlock();
                }
                
                Thread::sleepMilliseconds(1);
            }
        }
    }
};
