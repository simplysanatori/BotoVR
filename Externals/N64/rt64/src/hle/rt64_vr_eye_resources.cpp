//
// RT64
//

#include "rt64_workload_queue.h"

#include <algorithm>
#include <cstdlib>

#include "plume_vulkan.h"

namespace RT64 {
    static void swapChanges(FramebufferChangePool &a, FramebufferChangePool &b) {
        std::swap(a.newId, b.newId);
        a.changesMap.swap(b.changesMap);
    }

    void WorkloadQueue::threadVrSetupEyeSlots() {
        const uint32_t requested = VrEyeSlotRing::parseFrameSlots(getenv("RT64_VR_EYE_SLOTS"));
        const bool vulkan = (ext.createdGraphicsAPI == UserConfiguration::GraphicsAPI::Vulkan);
        // The Banjo host's XrGraphicsBindingVulkan2KHR names native queue 0. Its runtime
        // release/end-frame operations must see the eye submissions on that queue too.
        const uint32_t queueIndex = vulkan ? static_cast<plume::VulkanCommandQueue *>(ext.workloadGraphicsWorker->commandQueue.get())->queueIndex : UINT32_MAX;
        const bool supported = vrHost->supportsEyeSlots() && vulkan && (queueIndex == 0);
        vrEyeSlotRing.frameSlots = supported ? requested : 1;
        fprintf(stdout, "[vr-slots] frame_slots=%u recordings=%u host_supported=%u native_queue=%u (1=legacy)\n",
            vrEyeSlotRing.frameSlots, vrEyeSlotRing.enabled() ? vrEyeSlotRing.size() : 1, supported ? 1 : 0, queueIndex);
        if (!vrEyeSlotRing.enabled()) {
            // The copier and the HUD solver keep descriptors of the images they read: a resize frees those.
            ext.workloadGraphicsWorker->beforeResourceReset = [this]() {
                threadVrFinishSubmission();
                if (vrEyeCopier != nullptr) vrEyeCopier->invalidateSources();
                if (vrHudSolver != nullptr) vrHudSolver->invalidateSources();
            };
            return;
        }

        vrDrawUploader = std::make_unique<BufferUploader>(ext.device);
        for (uint32_t i = 0; i < vrEyeSlotRing.size(); ++i) {
            auto slot = std::make_unique<VrEyeSlot>();
            // All command lists use the EXISTING graphics queue: making RenderWorkers here
            // would let plume assign different native VkQueues, losing image/barrier ordering.
            slot->commandList = ext.workloadGraphicsWorker->commandQueue->createCommandList();
            slot->commandFence = ext.device->createCommandFence();
            slot->renderer = std::make_unique<FramebufferRenderer>(ext.workloadGraphicsWorker, false, ext.createdGraphicsAPI, ext.shaderLibrary);
            slot->framebufferManager = std::make_unique<RenderFramebufferManager>(ext.device);
            slot->rspProcessor = std::make_unique<RSPProcessor>(ext.device);
            slot->vertexProcessor = std::make_unique<VertexProcessor>(ext.device);
            slot->queries = ext.device->createQueryPool(3);
            if (vrPassMarkPool != nullptr) {
                slot->passQueries = ext.device->createQueryPool(128);
            }
            vrEyeSlots[i] = std::move(slot);
        }

        ext.workloadGraphicsWorker->beforeResourceReset = [this]() {
            vrLastEyeStats.resourceWaitMs += threadVrDrainEyeSlots();
            // Cached framebuffers/companions must not outlive the shared attachments they
            // refer to. The active manager is invalidated by the existing resized-target path.
            for (auto &slot : vrEyeSlots) {
                if (slot != nullptr) {
                    slot->framebufferManager->destroyAll();
                    if (slot->eyeCopier != nullptr) slot->eyeCopier->invalidateSources();
                }
            }
            if (vrEyeCopier != nullptr) vrEyeCopier->invalidateSources();
            if (vrHudSolver != nullptr) vrHudSolver->invalidateSources();
        };
    }

    double WorkloadQueue::threadVrRetireEyeSlot(uint32_t index, bool wait) {
        const std::scoped_lock lock(vrSubmissionMutex);
        const auto &submission = vrEyeSlotRing.submissions[index];
        if (!submission.pending) {
            return 0.0;
        }

        VrEyeSlot &slot = *vrEyeSlots[index];
        auto fence = static_cast<plume::VulkanCommandFence *>(slot.commandFence.get());
        const VkResult status = vkGetFenceStatus(fence->device->vk, fence->vk);
        if ((status != VK_SUCCESS) && (status != VK_NOT_READY)) {
            fprintf(stderr, "[vr-slots] vkGetFenceStatus failed: %d\n", int(status));
            std::abort();
        }
        if (!wait && (status == VK_NOT_READY)) {
            return 0.0;
        }

        ElapsedTimer timer;
        // Even a signalled fence must be reset once before its next submission. Plume's
        // waitForCommandFence does both; queryResults itself never uses QUERY_RESULT_WAIT.
        ext.workloadGraphicsWorker->commandQueue->waitForCommandFence(slot.commandFence.get());
        const double waited = (status == VK_NOT_READY) ? timer.elapsedMicroseconds() / 1000.0 : 0.0;
        slot.queries->queryResults();
        const uint64_t *times = slot.queries->getResults();
        slot.stats.gpuMs = double(times[1] - times[0]) / 1000000.0;
        slot.stats.gpuCopyMs = double(times[2] - times[1]) / 1000000.0;
        slot.stats.gpuAge = uint32_t(vrEyeSlotRing.frame - submission.frame);
        slot.stats.slotBufferBytes = threadVrEyeBufferBytes();
        rendererGPUProfiler.log(slot.stats.gpuMs);
        if ((slot.passQueries != nullptr) && (slot.passMarks.count > 1)) {
            slot.passQueries->queryResults();
            const uint64_t *marks = slot.passQueries->getResults();
            std::string line;
            char item[64];
            for (uint32_t m = 1; m < slot.passMarks.count; ++m) {
                const uint32_t label = slot.passMarks.labels[m - 1];
                const char *kind = (label >> 8) == 0 ? "setup" : (label >> 8) == 1 ? "dread" : (label >> 8) == 2 ? "dwrite" : (label >> 8) == 3 ? "fb" : (label >> 8) == 4 ? "copy" : "?";
                snprintf(item, sizeof(item), " %s%u=%.2f", kind, ((label >> 8) == 3) ? (label & 0xFF) : 0u, double(marks[m] - marks[m - 1]) / 1000000.0);
                line += item;
            }
            fprintf(stdout, "[vr-pass] frame=%llu eye=%u age=%u %u marks:%s\n",
                static_cast<unsigned long long>(submission.frame), submission.eye, slot.stats.gpuAge, slot.passMarks.count, line.c_str());
        }
        vrEyeSlotRing.retire(index);
        ext.textureCache->decrementLock();
        vrHost->eyeDone(submission.eye, slot.stats);
        return waited;
    }

    // Process in submission order, so a late sample cannot replace a newer eye's statistics.
    static std::vector<uint32_t> pendingInOrder(const VrEyeSlotRing &ring) {
        std::vector<uint32_t> indices;
        for (uint32_t i = 0; i < ring.size(); ++i) {
            if (ring.submissions[i].pending) {
                indices.push_back(i);
            }
        }
        std::sort(indices.begin(), indices.end(), [&](uint32_t a, uint32_t b) {
            return (ring.submissions[a].frame == ring.submissions[b].frame) ? a < b : ring.submissions[a].frame < ring.submissions[b].frame;
        });
        return indices;
    }

    void WorkloadQueue::threadVrPollEyeSlots() {
        const std::scoped_lock lock(vrSubmissionMutex);
        for (uint32_t i : pendingInOrder(vrEyeSlotRing)) {
            threadVrRetireEyeSlot(i, false);
        }
    }

    double WorkloadQueue::threadVrDrainEyeSlots() {
        const std::scoped_lock lock(vrSubmissionMutex);
        double waited = 0.0;
        for (uint32_t i : pendingInOrder(vrEyeSlotRing)) {
            waited += threadVrRetireEyeSlot(i, true);
        }
        return waited;
    }

    void WorkloadQueue::waitForVrResourceUsers(bool resetFramebuffers) {
        const std::scoped_lock lock(vrSubmissionMutex);
        // A present-queue mutation may use another native VkQueue. Waiting here establishes
        // completion but leaves query/readback retirement and fence reset on the workload thread.
        for (uint32_t i : pendingInOrder(vrEyeSlotRing)) {
            auto fence = static_cast<plume::VulkanCommandFence *>(vrEyeSlots[i]->commandFence.get());
            if (vkWaitForFences(fence->device->vk, 1, &fence->vk, VK_TRUE, UINT64_MAX) != VK_SUCCESS) {
                std::abort();
            }
        }
        if (resetFramebuffers && vrEyeSlotRing.enabled()) {
            for (auto &slot : vrEyeSlots) {
                if (slot != nullptr) {
                    slot->framebufferManager->destroyAll();
                    if (slot->eyeCopier != nullptr) slot->eyeCopier->invalidateSources();
                }
            }
        }
    }

    void WorkloadQueue::threadVrSwapEyeSlot(uint32_t index, Workload &workload) {
        VrEyeSlot &slot = *vrEyeSlots[index];
        const bool entering = (vrActiveSlot == nullptr);
        const uint32_t frameCount = framebufferRenderer->frameParams.frameCount;
        std::swap(ext.workloadGraphicsWorker->commandList, slot.commandList);
        std::swap(ext.workloadGraphicsWorker->commandFence, slot.commandFence);
        std::swap(framebufferRenderer, slot.renderer);
        framebufferRenderer->frameParams.frameCount = frameCount;
        std::swap(renderFramebufferManager, slot.framebufferManager);
        std::swap(rspProcessor, slot.rspProcessor);
        std::swap(vertexProcessor, slot.vertexProcessor);
        std::swap(queryPool, slot.queries);
        std::swap(vrPassMarkPool, slot.passQueries);
        std::swap(workload.drawBuffers, slot.drawBuffers);
        std::swap(workload.outputBuffers, slot.outputBuffers);
        std::swap(vrHiddenMask, slot.hiddenMask);
        std::swap(vrEyeCopier, slot.eyeCopier);
        swapChanges(scratchFbChangePool, slot.scratchChanges);
        auto &manager = ext.sharedResources->framebufferManager;
        swapChanges(manager.scratchChangePool, slot.operationChanges);
        manager.descriptorReinterpretSets.swap(slot.reinterpretSets);
        std::swap(manager.descriptorReinterpretSetsCount, slot.reinterpretCount);
        if (entering) {
            vrActiveSlot = &slot;
            vrActiveSlotIndex = index;
            slot.workloadIndex = uint32_t(&workload - workloads.data());
            manager.scratchChangePool.reset();
            for (auto &entry : slot.nativeTargets) {
                entry.second->resetBufferHistory();
            }
            ext.workloadGraphicsWorker->nativeTargetForEye = [this](uint32_t address) -> NativeTarget & {
                auto &target = vrActiveSlot->nativeTargets[address];
                if (target == nullptr) {
                    target = std::make_unique<NativeTarget>();
                }
                return *target;
            };
        }
        else {
            vrActiveSlot = nullptr;
            ext.workloadGraphicsWorker->nativeTargetForEye = {};
        }
    }

    void WorkloadQueue::threadVrUploadEyeInputs(Workload &workload) {
        // Copy even the eye-independent workload inputs into the recording slot. This lets
        // the producer recycle its workload buffers without fencing every game-frame advance.
        // The uploader threads themselves are shared: only their GPU staging/destination
        // buffers need slots, and all CPU writes finish before the swap is restored.
        const DrawRanges savedRanges = workload.drawRanges;
        workload.resetDrawDataRanges();
        workload.updateDrawDataRanges();
        workload.uploadDrawData(ext.workloadGraphicsWorker, vrDrawUploader.get());
        workload.drawRanges = savedRanges;
        ext.workloadExtrasUploader->submit(ext.workloadGraphicsWorker, {
            { workload.drawData.extraParams.data(), { 0, workload.drawData.extraParams.size() }, sizeof(interop::ExtraParams), RenderBufferFlag::STORAGE, {}, &workload.drawBuffers.extraParamsBuffer }
        });
        workload.updateOutputBuffers(ext.workloadGraphicsWorker);
    }

    static uint64_t drawBufferBytes(const DrawBuffers &d) {
        const BufferPair *pairs[] = {
            &d.positionBuffer, &d.velocityBuffer, &d.texcoordBuffer, &d.texcoordVelocityBuffer, &d.normalColorBuffer,
            &d.viewProjIndicesBuffer, &d.worldIndicesBuffer, &d.fogIndicesBuffer, &d.lightIndicesBuffer, &d.lightCountsBuffer,
            &d.lookAtIndicesBuffer, &d.faceIndicesBuffer, &d.modifyPosUintsBuffer, &d.rdpParamsBuffer, &d.rspParamsBuffer,
            &d.extraParamsBuffer, &d.renderParamsBuffer, &d.rdpTilesBuffer, &d.gpuTilesBuffer, &d.rspViewportsBuffer,
            &d.rspFogBuffer, &d.rspLightsBuffer, &d.rspLookAtBuffer, &d.worldTransformsBuffer, &d.viewProjTransformsBuffer,
            &d.viewProjFogRemapsBuffer, &d.prevWorldTransformsBuffer, &d.invTWorldTransformsBuffer, &d.triPosBuffer, &d.triTcBuffer, &d.triColorBuffer
        };
        uint64_t size = 0;
        for (const BufferPair *p : pairs) {
            size += 2 * p->allocatedSize;
        }
        return size;
    }

    uint64_t WorkloadQueue::threadVrEyeBufferBytes() const {
        uint64_t size = 0;
        for (const auto &slot : vrEyeSlots) {
            if (slot == nullptr) {
                continue;
            }
            // An exceptional growth drain can retire an older slot while another is active.
            const bool active = (slot.get() == vrActiveSlot);
            size += drawBufferBytes(active ? workloads[slot->workloadIndex].drawBuffers : slot->drawBuffers);
            const OutputBuffers &o = active ? workloads[slot->workloadIndex].outputBuffers : slot->outputBuffers;
            size += o.screenPosBuffer.allocatedSize + o.genTexCoordBuffer.allocatedSize + o.shadedColBuffer.allocatedSize
                + o.worldPosBuffer.allocatedSize + o.worldNormBuffer.allocatedSize + o.worldVelBuffer.allocatedSize + o.testZIndexBuffer.allocatedSize;
            const FramebufferRenderer &r = active ? *framebufferRenderer : *slot->renderer;
            size += 2 * (r.renderIndicesBuffer.allocatedSize + r.interleavedRastersBuffer.allocatedSize + r.frameParamsBuffer.allocatedSize);
            size += 256 * r.framebufferVector.size();
            for (const auto &entry : slot->nativeTargets) {
                const NativeTarget &n = *entry.second;
                size += n.changeCountBuffer ? 8 : 0;
                for (const auto &read : n.readBufferHistory) {
                    size += read.nativeBufferSize * (read.nativeUploadBuffer ? 2 : 1);
                }
                for (const auto &write : n.writeBufferHistory) {
                    size += write.nativeReadbackBufferSize;
                }
            }
        }
        return size;
    }
}
