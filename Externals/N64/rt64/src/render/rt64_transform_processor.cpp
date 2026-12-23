//
// RT64
//

#include "rt64_transform_processor.h"

#include "common/rt64_math.h"
#include "hle/rt64_game_frame.h"
#include "hle/rt64_workload_queue.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace RT64 {
    // TransformProcessor
    
    TransformProcessor::TransformProcessor() { }

    TransformProcessor::~TransformProcessor() { }

    void TransformProcessor::setup(RenderWorker *worker) {
        bufferUploader = std::make_unique<BufferUploader>(worker->device);
    }

    void TransformProcessor::process(const ProcessParams &p) {
        for (uint32_t w : p.curFrame->workloads) {
            Workload &workload = p.workloadQueue->workloads[w];
            DrawData &drawData = workload.drawData;
            const bool prevFrameValid = (p.prevFrame != nullptr) && p.curFrame->frameMap.workloads[w].mapped;
            auto &lerpWorldTransforms = drawData.lerpWorldTransforms;
            auto &invTWorldTransforms = drawData.invTWorldTransforms;
            auto &prevWorldTransforms = drawData.prevWorldTransforms;
            lerpWorldTransforms.clear();
            invTWorldTransforms.clear();
            prevWorldTransforms.clear();

            hlslpp::float4x4 prevMatrix, curMatrix, invMatrix, invTMatrix;

            // Match with the previous frame and interpolate the transforms.
            if (prevFrameValid) {
                const GameFrameMap::WorkloadMap &workloadMap = p.curFrame->frameMap.workloads[w];
                const DrawData &prevDrawData = p.workloadQueue->workloads[workloadMap.prevWorkloadIndex].drawData;
                for (size_t t = 0; t < drawData.worldTransforms.size(); t++) {
                    const GameFrameMap::TransformMap &transformMap = workloadMap.transforms[t];
                    if (transformMap.mapped) {
                        const hlslpp::float4x4 &prevTransform = prevDrawData.worldTransforms[workloadMap.transforms[t].prevTransformIndex];
                        const hlslpp::float4x4 &curTransform = drawData.worldTransforms[t];
                        prevMatrix = transformMap.rigidBody.lerp(p.prevFrameWeight, prevTransform, curTransform, true);
                        curMatrix = transformMap.rigidBody.lerp(p.curFrameWeight, prevTransform, curTransform, true);
                        invMatrix = hlslpp::inverse(curMatrix);
                        invTMatrix = hlslpp::transpose(invMatrix);
                        lerpWorldTransforms.emplace_back(curMatrix);
                        invTWorldTransforms.emplace_back(invTMatrix);
                        prevWorldTransforms.emplace_back(prevMatrix);
                    }
                    else {
                        invMatrix = hlslpp::inverse(drawData.worldTransforms[t]);
                        invTMatrix = hlslpp::transpose(invMatrix);
                        lerpWorldTransforms.emplace_back(drawData.worldTransforms[t]);
                        invTWorldTransforms.emplace_back(invTMatrix);
                        prevWorldTransforms.emplace_back(drawData.worldTransforms[t]);
                    }
                }
            }
            // Copy as normal and just generate the inverse of the transforms.
            else {
                for (size_t t = 0; t < drawData.worldTransforms.size(); t++) {
                    invMatrix = hlslpp::inverse(drawData.worldTransforms[t]);
                    invTMatrix = hlslpp::transpose(invMatrix);
                    invTWorldTransforms.push_back(invTMatrix);
                }

#           if RT64_VR
                // Eye passes with billboards upload copies like interpolated transforms, turned
                // below when there is a viewpoint.
                if ((p.vrBillboardGroupCount > 0) || !drawData.vrSkyTransforms.empty() || !drawData.vrFlatSkyTransforms.empty()) {
                    lerpWorldTransforms = drawData.worldTransforms;
                    prevWorldTransforms = drawData.worldTransforms;
                }
#           endif
            }

#       if RT64_VR
            if ((p.vrBillboardGroupCount > 0) && (drawData.vrBillboardViewpointRank > 0) && (lerpWorldTransforms.size() == drawData.worldTransforms.size())) {
                faceBillboards(p, drawData);
            }

            if (drawData.vrSkyOffsetValid && (lerpWorldTransforms.size() == drawData.worldTransforms.size())) {
                const size_t skyCount = std::min(drawData.vrSkyTransforms.size(), lerpWorldTransforms.size());
                for (size_t t = 0; t < skyCount; t++) {
                    if (drawData.vrSkyTransforms[t] == 0) {
                        continue;
                    }

                    for (interop::float4x4 *matrix : { &lerpWorldTransforms[t], &prevWorldTransforms[t] }) {
                        for (int c = 0; c < 3; c++) {
                            (*matrix)[3][c] = (*matrix)[3][c] + drawData.vrSkyOffset[c] * (*matrix)[3][3];
                        }
                    }

                    invTWorldTransforms[t] = hlslpp::transpose(hlslpp::inverse(lerpWorldTransforms[t]));
                }
            }

            if (drawData.vrFlatSkyMatrixValid && (lerpWorldTransforms.size() == drawData.worldTransforms.size())) {
                const size_t skyCount = std::min(drawData.vrFlatSkyTransforms.size(), lerpWorldTransforms.size());
                for (size_t t = 0; t < skyCount; t++) {
                    if (drawData.vrFlatSkyTransforms[t] != 0) {
                        lerpWorldTransforms[t] = hlslpp::mul(hlslpp::float4x4(lerpWorldTransforms[t]), hlslpp::float4x4(drawData.vrFlatSkyMatrix));
                        prevWorldTransforms[t] = lerpWorldTransforms[t];
                    }
                }
            }
#       endif
        }
    }

#if RT64_VR
    void TransformProcessor::faceBillboards(const ProcessParams &p, DrawData &drawData) {
        // Diagnostics: RT64_VR_LOG_BILLBOARDS=<period> logs every period-th call (1 means 600) how
        // many billboards were turned, and the first one before and after.
        static const uint64_t logPeriod = (getenv("RT64_VR_LOG_BILLBOARDS") != nullptr) ? std::max<uint64_t>(1, strtoull(getenv("RT64_VR_LOG_BILLBOARDS"), nullptr, 10)) : 0;
        static uint64_t logCalls = 0;
        const bool logThis = (logPeriod > 0) && ((logCalls++ % ((logPeriod == 1) ? 600 : logPeriod)) == 0);
        uint32_t turned[4] = {};
        bool loggedFirst = false;
        const size_t transformCount = std::min(drawData.worldTransforms.size(), drawData.worldTransformGroups.size());

        // The billboards, and the bounds of each one's vertices (local coordinates). A billboard
        // turns about its origin, unless the origin lies outside its vertices' bounds: then the
        // game turned it about a point of its own (a map's billboard nodes pivot at the node, far
        // from the map origin), and it turns about the bounds' centre.
        thread_local std::vector<uint8_t> modes;
        thread_local std::vector<hlslpp::float3> boundsMin, boundsMax;
        modes.assign(transformCount, uint8_t(VrBillboardMode::None));
        bool anyBillboard = false;
        for (size_t t = 0; t < transformCount; t++) {
            const uint32_t groupIndex = drawData.worldTransformGroups[t];
            if (groupIndex < drawData.transformGroups.size()) {
                modes[t] = uint8_t(vrBillboardMode(p.vrBillboardGroups, p.vrBillboardGroupCount, drawData.transformGroups[groupIndex].matrixId));
                anyBillboard = anyBillboard || (modes[t] != uint8_t(VrBillboardMode::None));
            }
        }

        // Diagnostics: untagged model matrices that face the game camera like a billboard (their
        // Z axis, or X x Y, along the camera's back axis): candidates for the profile's groups.
        if (logThis) {
            const hlslpp::float3 back = hlslpp::normalize(hlslpp::float3(drawData.vrBillboardGameBack[0], drawData.vrBillboardGameBack[1], drawData.vrBillboardGameBack[2]));
            uint32_t candidates = 0;
            uint32_t ids[8] = {};
            uint32_t idCount = 0;
            for (size_t t = 0; t < transformCount; t++) {
                if (modes[t] != uint8_t(VrBillboardMode::None)) {
                    continue;
                }

                const interop::float4x4 &w = drawData.worldTransforms[t];
                hlslpp::float3 z(w[2][0], w[2][1], w[2][2]);
                if (float(hlslpp::length(z)) < 1e-6f) {
                    z = hlslpp::cross(hlslpp::float3(w[0][0], w[0][1], w[0][2]), hlslpp::float3(w[1][0], w[1][1], w[1][2]));
                }

                if ((float(hlslpp::length(z)) < 1e-6f) || (std::fabs(float(hlslpp::dot(hlslpp::normalize(z), back))) < 0.99995f)) {
                    continue;
                }

                candidates++;
                const uint32_t groupIndex = drawData.worldTransformGroups[t];
                const uint32_t id = (groupIndex < drawData.transformGroups.size()) ? drawData.transformGroups[groupIndex].matrixId : 0;
                bool seen = false;
                for (uint32_t i = 0; i < idCount; i++) {
                    seen = seen || (ids[i] == id);
                }

                if (!seen && (idCount < 8)) {
                    ids[idCount++] = id;
                }
            }

            fprintf(stdout, "[rt64-vr] untagged camera-facing matrices: %u (groups %08X %08X %08X %08X %08X %08X %08X %08X)\n", candidates,
                ids[0], ids[1], ids[2], ids[3], ids[4], ids[5], ids[6], ids[7]);
        }

        if (!anyBillboard) {
            if (logThis) {
                fflush(stdout);
            }

            return;
        }

        boundsMin.assign(transformCount, hlslpp::float3(FLT_MAX, FLT_MAX, FLT_MAX));
        boundsMax.assign(transformCount, hlslpp::float3(-FLT_MAX, -FLT_MAX, -FLT_MAX));
        const size_t vertexCount = std::min(drawData.worldIndices.size(), drawData.posFloats.size() / 3);
        for (size_t v = 0; v < vertexCount; v++) {
            const uint16_t t = drawData.worldIndices[v];
            if ((t < transformCount) && (modes[t] != uint8_t(VrBillboardMode::None))) {
                const hlslpp::float3 position(drawData.posFloats[v * 3 + 0], drawData.posFloats[v * 3 + 1], drawData.posFloats[v * 3 + 2]);
                boundsMin[t] = hlslpp::min(boundsMin[t], position);
                boundsMax[t] = hlslpp::max(boundsMax[t], position);
            }
        }

        for (size_t t = 0; t < transformCount; t++) {
            const VrBillboardMode mode = VrBillboardMode(modes[t]);
            if (mode == VrBillboardMode::None) {
                continue;
            }

            const uint32_t groupIndex = drawData.worldTransformGroups[t];
            float pivot[3] = {};
            if (float(boundsMin[t].x) <= float(boundsMax[t].x)) {
                const float slack = 1.0f;
                const bool originInside =
                    (float(boundsMin[t].x) - slack <= 0.0f) && (float(boundsMax[t].x) + slack >= 0.0f) &&
                    (float(boundsMin[t].y) - slack <= 0.0f) && (float(boundsMax[t].y) + slack >= 0.0f) &&
                    (float(boundsMin[t].z) - slack <= 0.0f) && (float(boundsMax[t].z) + slack >= 0.0f);
                if (!originInside) {
                    const hlslpp::float3 centre = (boundsMin[t] + boundsMax[t]) * 0.5f;
                    pivot[0] = float(centre.x);
                    pivot[1] = float(centre.y);
                    pivot[2] = float(centre.z);
                }
            }

            // The current and the previous (motion) matrix face the same point, so turning the
            // head never reads as the billboard's own motion.
            auto face = [&](interop::float4x4 &matrix) {
                float m[16];
                for (int r = 0; r < 4; r++) {
                    for (int c = 0; c < 4; c++) {
                        m[r * 4 + c] = matrix[r][c];
                    }
                }

                if (!vrFaceBillboard(m, drawData.vrBillboardViewpoint, mode, drawData.vrBillboardGameViewpoint, pivot)) {
                    return false;
                }

                for (int r = 0; r < 4; r++) {
                    for (int c = 0; c < 3; c++) {
                        matrix[r][c] = m[r * 4 + c];
                    }
                }

                return true;
            };

            interop::float4x4 before = drawData.lerpWorldTransforms[t];
            if (face(drawData.lerpWorldTransforms[t])) {
                drawData.invTWorldTransforms[t] = hlslpp::transpose(hlslpp::inverse(drawData.lerpWorldTransforms[t]));
                face(drawData.prevWorldTransforms[t]);
                turned[uint32_t(mode)]++;
                if (logThis && !loggedFirst) {
                    loggedFirst = true;
                    const interop::float4x4 &after = drawData.lerpWorldTransforms[t];
                    fprintf(stdout, "[rt64-vr] billboard group %08X at %.1f %.1f %.1f (pivot %.1f %.1f %.1f), viewpoint %.1f %.1f %.1f: z axis %.3f %.3f %.3f -> %.3f %.3f %.3f, y axis %.3f %.3f %.3f -> %.3f %.3f %.3f\n",
                        drawData.transformGroups[groupIndex].matrixId, after[3][0], after[3][1], after[3][2], pivot[0], pivot[1], pivot[2],
                        drawData.vrBillboardViewpoint[0], drawData.vrBillboardViewpoint[1], drawData.vrBillboardViewpoint[2],
                        before[2][0], before[2][1], before[2][2], after[2][0], after[2][1], after[2][2],
                        before[1][0], before[1][1], before[1][2], after[1][0], after[1][1], after[1][2]);
                }
            }
            else if (logThis) {
                turned[0]++;
            }
        }

        if (logThis) {
            fprintf(stdout, "[rt64-vr] billboards turned: %u cylindrical, %u spherical, %u matching, %u left (degenerate) of %zu transforms\n", turned[1], turned[2], turned[3], turned[0], transformCount);
            fflush(stdout);
        }
    }
#endif
    
    void TransformProcessor::upload(const ProcessParams &p) {
        uploads.clear();

        for (uint32_t w : p.curFrame->workloads) {
            const bool prevFrameValid = (p.prevFrame != nullptr);
            Workload &workload = p.workloadQueue->workloads[w];
            const DrawData &drawData = workload.drawData;
            DrawBuffers &drawBuffers = workload.drawBuffers;
            const interop::float4x4 *worldMatrices = prevFrameValid ? drawData.lerpWorldTransforms.data() : drawData.worldTransforms.data();
            const interop::float4x4 *prevWorldMatrices = prevFrameValid ? drawData.prevWorldTransforms.data() : drawData.worldTransforms.data();
            const interop::float4x4 *invTWorldMatrices = drawData.invTWorldTransforms.data();
            std::pair<size_t, size_t> uploadRange = { 0, drawData.worldTransforms.size() };
            uploads.emplace_back(BufferUploader::Upload{ worldMatrices, uploadRange, sizeof(interop::float4x4), RenderBufferFlag::STORAGE, { }, &drawBuffers.worldTransformsBuffer });
            uploads.emplace_back(BufferUploader::Upload{ prevWorldMatrices, uploadRange, sizeof(interop::float4x4), RenderBufferFlag::STORAGE, { }, &drawBuffers.prevWorldTransformsBuffer });
            uploads.emplace_back(BufferUploader::Upload{ invTWorldMatrices, uploadRange, sizeof(interop::float4x4), RenderBufferFlag::STORAGE, { }, &drawBuffers.invTWorldTransformsBuffer });
        }

        bufferUploader->submit(p.worker, uploads);
    }
};