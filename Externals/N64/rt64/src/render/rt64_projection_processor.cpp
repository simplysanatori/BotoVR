//
// RT64
//

#include "rt64_projection_processor.h"

#include <cmath>

#include "common/rt64_math.h"
#include "hle/rt64_workload_queue.h"
#if RT64_VR
#include <algorithm>
#include <cstdio>
#include <cstdlib>

#include "shared/rt64_projection_fog.h"
#endif

namespace RT64 {
    inline void adjustProjectionMatrix(interop::float4x4 &matrix, const float aspectRatioScale) {
        matrix[0][0] *= aspectRatioScale;
        matrix[1][0] *= aspectRatioScale;
        matrix[2][0] *= aspectRatioScale;
        matrix[3][0] *= aspectRatioScale;
    }
    
    // ProjectionProcessor

    ProjectionProcessor::ProjectionProcessor() { }

    ProjectionProcessor::~ProjectionProcessor() {
        bufferUploader.reset(nullptr);
    }

    void ProjectionProcessor::setup(RenderWorker *worker) {
        bufferUploader = std::make_unique<BufferUploader>(worker->device);
    }

    void ProjectionProcessor::process(const ProcessParams &p) {
        for (uint32_t w : p.curFrame->workloads) {
            Workload &workload = p.workloadQueue->workloads[w];
            DrawData &drawData = workload.drawData;

            // Copy the data.
            drawData.modViewTransforms = drawData.viewTransforms;
            drawData.modProjTransforms = drawData.projTransforms;
            drawData.modViewProjTransforms = drawData.viewProjTransforms;
#       if RT64_VR
            drawData.modViewProjFogRemaps = drawData.viewProjFogRemaps;
            drawData.vrBillboardViewpointRank = 0;
            drawData.vrSkyOffsetValid = false;
            drawData.vrFlatSkyMatrixValid = false;
            drawData.vrFarMapValid = false;
#       endif
            drawData.prevViewTransforms = drawData.viewTransforms;
            drawData.prevProjTransforms = drawData.projTransforms;
            drawData.prevViewProjTransforms = drawData.viewProjTransforms;
        }

#   if RT64_VR
        // Diagnostics: RT64_VR_LOG_PROJECTIONS=<period> (1 means 300) also lists, for one left-eye
        // pass in each period, every projection the pass processes and whether it took the eye
        // camera, with the game's and the eye's forward vectors.
        static const uint64_t logPeriod = (getenv("RT64_VR_LOG_PROJECTIONS") != nullptr) ? std::max<uint64_t>(1, strtoull(getenv("RT64_VR_LOG_PROJECTIONS"), nullptr, 10)) : 0;
        static uint64_t logCount = 0;
        vrLogPass = (logPeriod > 0) && (p.vrEye == 0) && ((++logCount % ((logPeriod == 1) ? 300 : logPeriod)) == 0);
        if (vrLogPass) {
            printf("[vr-proj] left eye pass: main %08X, camera groups %08X %08X\n", p.vrMainColorAddress, p.vrCameraGroups[0], p.vrCameraGroups[1]);
        }
#   endif

        for (size_t s = 0; s < p.curFrame->perspectiveScenes.size(); s++) {
            processScene(p, p.curFrame->perspectiveScenes[s], s);
        }

        for (size_t s = 0; s < p.curFrame->orthographicScenes.size(); s++) {
            processScene(p, p.curFrame->orthographicScenes[s], s);
        }
    }

#if RT64_VR
    // What a point goes through before the eye's camera to end where the game's own puts it, at
    // the eye's depth, which the fog is taken from. In doubles: the depth terms nearly cancel.
    static bool gameFromEye(const interop::float4x4 &gameView, const interop::float4x4 &gameProj, const float eyeView[16], const float eyeProj[16], const ProjectionFogRemap &fog, interop::float4x4 &result) {
        double rows[4][8] = {};
        for (int r = 0; r < 4; r++) {
            for (int c = 0; c < 4; c++) {
                for (int k = 0; k < 4; k++) {
                    // Transposed, for result * eye = game with vectors as rows.
                    rows[c][r] += double(eyeView[r * 4 + k]) * double(eyeProj[k * 4 + c]);
                    rows[c][4 + r] += double(gameView[r][k]) * double(gameProj[k][c]);
                }
            }
        }

        for (int r = 0; r < 4; r++) {
            rows[2][4 + r] = (rows[2][4 + r] - rows[3][4 + r] * fog.b) / fog.a;
        }

        for (int i = 0; i < 4; i++) {
            int pivot = i;
            for (int r = i + 1; r < 4; r++) {
                pivot = (std::fabs(rows[r][i]) > std::fabs(rows[pivot][i])) ? r : pivot;
            }

            if (!(std::fabs(rows[pivot][i]) > 1e-12)) {
                return false;
            }

            std::swap(rows[i], rows[pivot]);
            for (int r = 0; r < 4; r++) {
                const double factor = (r != i) ? (rows[r][i] / rows[i][i]) : 0.0;
                for (int c = i; (c < 8) && (r != i); c++) {
                    rows[r][c] -= factor * rows[i][c];
                }
            }
        }

        for (int r = 0; r < 4; r++) {
            for (int c = 0; c < 4; c++) {
                result[r][c] = float(rows[c][4 + r] / rows[c][c]);
            }
        }

        return true;
    }
#endif

    void ProjectionProcessor::processScene(const ProcessParams &p, const GameScene &scene, size_t sceneIndex) {
        for (size_t i = 0; i < scene.projections.size(); i++) {
            const GameIndices::Projection &sceneProj = scene.projections[i];
            Workload &workload = p.workloadQueue->workloads[sceneProj.workloadIndex];
            DrawData &drawData = workload.drawData;
            const FramebufferPair &fbPair = workload.fbPairs[sceneProj.fbPairIndex];
            const Projection &proj = fbPair.projections[sceneProj.projectionIndex];
            const uint16_t viewportOrigin = drawData.viewportOrigins[proj.transformsIndex];
            assert(proj.transformsIndex > 0);

            // Skip projections that didn't actually draw anything.
            if (proj.scissorRect.isNull()) {
                continue;
            }

            // Check the current mapping for the projection.
            const interop::float4x4 *prevProjMatrix = nullptr;
            const interop::float4x4 *prevViewMatrix = nullptr;
            const RigidBody *rigidBody = nullptr;
            const GameFrameMap::WorkloadMap &workloadMap = p.curFrame->frameMap.workloads[sceneProj.workloadIndex];
            if ((p.prevFrame != nullptr) && workloadMap.mapped && !workload.debuggerCamera.enabled) {
                const GameFrameMap::ViewProjectionMap &viewProjMap = workloadMap.viewProjections[proj.transformsIndex];
                if (viewProjMap.mapped) {
                    const Workload &prevWorkload = p.workloadQueue->workloads[workloadMap.prevWorkloadIndex];
                    prevViewMatrix = &prevWorkload.drawData.viewTransforms[viewProjMap.prevTransformIndex];
                    prevProjMatrix = &prevWorkload.drawData.projTransforms[viewProjMap.prevTransformIndex];
                    rigidBody = &viewProjMap.rigidBody;
                }
            }

            const uint32_t curProjGroupIndex = workload.drawData.viewProjTransformGroups[proj.transformsIndex];
            const TransformGroup &curProjGroup = workload.drawData.transformGroups[curProjGroupIndex];
            bool adjustAspectRatio = (curProjGroup.aspectMode == G_EX_ASPECT_ADJUST);
            if (curProjGroup.aspectMode == G_EX_ASPECT_AUTO) {
                FixedRect intersectionRect = proj.scissorRect;
                if (proj.usesViewport()) {
                    const interop::RSPViewport &viewport = drawData.rspViewports[proj.transformsIndex];
                    const int16_t *viewportClipRatios = &drawData.viewportClipRatios[proj.transformsIndex * 4];
                    intersectionRect = intersectionRect.intersection(viewport.rect(viewportClipRatios));
                }

                if (!intersectionRect.isEmpty()) {
                    bool coversWholeWidth = (intersectionRect.ulx <= fbPair.scissorRect.ulx) && (intersectionRect.lrx >= fbPair.scissorRect.lrx);
                    bool horizontalRatio = (intersectionRect.width(true, true) > intersectionRect.height(true, true));
                    adjustAspectRatio = (viewportOrigin == G_EX_ORIGIN_NONE) && coversWholeWidth && horizontalRatio;
                }
            }
 
            float projRatioScale = adjustAspectRatio ? (1.0f / p.aspectRatioScale) : 1.0f;
            interop::float4x4 &viewMatrix = drawData.modViewTransforms[proj.transformsIndex];
            interop::float4x4 &projMatrix = drawData.modProjTransforms[proj.transformsIndex];
            interop::float4x4 &viewProjMatrix = drawData.modViewProjTransforms[proj.transformsIndex];
            viewMatrix = drawData.viewTransforms[proj.transformsIndex];
            projMatrix = drawData.projTransforms[proj.transformsIndex];
            viewProjMatrix = drawData.viewProjTransforms[proj.transformsIndex];

            // Debugger camera.
            if (workload.debuggerCamera.enabled && (proj.type == Projection::Type::Perspective) && (workload.debuggerCamera.sceneIndex == sceneIndex)) {
                viewMatrix = workload.debuggerCamera.viewMatrix;
                projMatrix = workload.debuggerCamera.projMatrix;
            }

            adjustProjectionMatrix(projMatrix, projRatioScale);

            interop::float4x4 &prevViewTransform = drawData.prevViewTransforms[proj.transformsIndex];
            interop::float4x4 &prevProjTransform = drawData.prevProjTransforms[proj.transformsIndex];
            if ((prevProjMatrix != nullptr) && (prevViewMatrix != nullptr) && (rigidBody != nullptr)) {
                const interop::float4x4 curViewTransform = viewMatrix;
                const interop::float4x4 curProjTransform = projMatrix;
                interop::float4x4 adjustedPrevProj = *prevProjMatrix;
                adjustProjectionMatrix(adjustedPrevProj, projRatioScale);
                viewMatrix = rigidBody->lerp(p.curFrameWeight, *prevViewMatrix, curViewTransform, true);
                prevViewTransform = rigidBody->lerp(p.prevFrameWeight, *prevViewMatrix, curViewTransform, true);

                // We only interpolate the projection if the view matrix has been interpolated.
                const bool interpolateProjection = rigidBody->lerpTranslation || rigidBody->lerpRotation;
                if (interpolateProjection) {
                    projMatrix = lerpMatrix(adjustedPrevProj, curProjTransform, p.curFrameWeight);
                    prevProjTransform = lerpMatrix(adjustedPrevProj, curProjTransform, p.prevFrameWeight);
                }
                else {
                    projMatrix = curProjTransform;
                    prevProjTransform = curProjTransform;
                }
            }
            else {
                prevViewTransform = viewMatrix;
                prevProjTransform = projMatrix;
            }

#       if RT64_VR
            // Eye pass: the camera takes the eye's view and projection, built by the host from the
            // interpolated game camera (rt64_vr.h). The previous transforms follow, so nothing
            // reads the head's motion as object motion.
            VrHost *vrHost = (p.vrEye >= 0) ? GetVrHost() : nullptr;
            if ((vrHost != nullptr) && isVrCamera(workload, fbPair, proj, p.vrMainColorAddress, p.vrCameraGroups)) {
                float gameView[16], gameProj[16], eyeView[16], eyeProj[16];
                for (int r = 0; r < 4; r++) {
                    for (int c = 0; c < 4; c++) {
                        gameView[r * 4 + c] = viewMatrix[r][c];
                        gameProj[r * 4 + c] = projMatrix[r][c];
                    }
                }

                const uint32_t cameraGroupIndex = drawData.viewProjTransformGroups[proj.transformsIndex];
                vrHost->eyeCameraGroup(drawData.transformGroups[cameraGroupIndex].matrixId);
                vrHost->eyeCamera(uint32_t(p.vrEye), gameView, gameProj, eyeView, eyeProj);
                const float frameWidth = float(std::max(uint32_t(fbPair.colorImage.width), 1U));
                const float frameHeight = (workload.viFbSize[1] > 0) ? float(workload.viFbSize[1]) : 240.0f;
                const interop::RSPViewport &viewport = drawData.rspViewports[proj.transformsIndex];
                const int16_t unitRatios[4] = { -1, -1, 1, 1 };
                const bool wholeEye = p.vrOpenRim && (viewport.scale.x != 0.0f) && (viewport.scale.y != 0.0f) &&
                    vrFillsFrame(viewport.rect(unitRatios), drawData.vrFrame);
                if (!drawData.vrFarMapValid && (eyeProj[0] != 0.0f) && (eyeProj[5] != 0.0f)) {
                    // The eye's rotation in the game camera's space, and the projection as the game
                    // made it: its 2D isn't widened with the world.
                    interop::float4x4 eye;
                    for (int r = 0; r < 4; r++) {
                        for (int c = 0; c < 4; c++) {
                            eye[r][c] = eyeView[r * 4 + c];
                        }
                    }

                    const interop::float4x4 turn = hlslpp::mul(hlslpp::inverse(hlslpp::float4x4(eye)), hlslpp::float4x4(viewMatrix));
                    const interop::float4x4 &own = drawData.projTransforms[proj.transformsIndex];
                    const float eyeW = std::fabs(eyeProj[11]), gameW = std::fabs(own[2][3]);
                    // Three corners of the eye's image, each to the direction it shows and from that
                    // to its place in the game's frame. What is between them follows.
                    const float corners[3][2] = { { 1.0f, 0.0f }, { 0.0f, 1.0f }, { 0.0f, 0.0f } };
                    for (int k = 0; k < 3; k++) {
                        const float x = wholeEye ? (corners[k][0] * 2.0f - 1.0f) : ((corners[k][0] * frameWidth - viewport.translate.x) / viewport.scale.x);
                        const float y = wholeEye ? (1.0f - corners[k][1] * 2.0f) : ((viewport.translate.y - corners[k][1] * frameHeight) / viewport.scale.y);
                        const float d[3] = { (x * eyeW + eyeProj[8]) / eyeProj[0], (y * eyeW + eyeProj[9]) / eyeProj[5], -1.0f };
                        float g[3];
                        for (int c = 0; c < 3; c++) {
                            g[c] = d[0] * turn[0][c] + d[1] * turn[1][c] + d[2] * turn[2][c];
                        }

                        const float w = -g[2] * gameW;
                        drawData.vrFarMap[k][0] = (w * viewport.translate.x + (g[0] * own[0][0] + g[2] * own[2][0]) * viewport.scale.x) / frameWidth;
                        drawData.vrFarMap[k][1] = (w * viewport.translate.y - (g[1] * own[1][1] + g[2] * own[2][1]) * viewport.scale.y) / frameHeight;
                        drawData.vrFarMap[k][2] = w;
                    }

                    for (int k = 0; k < 2; k++) {
                        for (int c = 0; c < 3; c++) {
                            drawData.vrFarMap[k][c] -= drawData.vrFarMap[2][c];
                        }
                    }

                    const float gainX = viewport.scale.x / (gameW * frameWidth), gainY = viewport.scale.y / (gameW * frameHeight);
                    drawData.vrFarLens[0] = viewport.translate.x / frameWidth - own[2][0] * gainX;
                    drawData.vrFarLens[1] = viewport.translate.y / frameHeight + own[2][1] * gainY;
                    drawData.vrFarLens[2] = own[0][0] * gainX;
                    drawData.vrFarLens[3] = own[1][1] * gainY;
                    drawData.vrFarMapValid = (gameW > 0.0f) && (std::fabs(drawData.vrFarLens[2]) > 1e-6f) && (std::fabs(drawData.vrFarLens[3]) > 1e-6f);
                }

                if (!drawData.vrSkyTransforms.empty() && !drawData.vrSkyOffsetValid && (eyeProj[0] != 0.0f)) {
                    // From the game's camera to the eye, in the world's space. A panel's eyes are
                    // beside the camera by their projection only.
                    const interop::float4x4 gameCamera = hlslpp::inverse(hlslpp::float4x4(viewMatrix));
                    interop::float4x4 eyeCamera;
                    for (int r = 0; r < 4; r++) {
                        for (int c = 0; c < 4; c++) {
                            eyeCamera[r][c] = eyeView[r * 4 + c];
                        }
                    }

                    eyeCamera = hlslpp::inverse(hlslpp::float4x4(eyeCamera));
                    const float offset = (gameProj[12] - eyeProj[12]) / eyeProj[0];
                    for (int c = 0; c < 3; c++) {
                        drawData.vrSkyOffset[c] = eyeCamera[3][c] - gameCamera[3][c] + offset * gameCamera[0][c];
                    }

                    drawData.vrSkyOffsetValid = true;
                }

                const ProjectionFogRemap fog = projectionFogRemap(gameProj, eyeProj);
                if (wholeEye) {
                    // The viewport doesn't squeeze the eye: its picture spans the whole image.
                    const float scaleX = frameWidth * 0.5f / viewport.scale.x, offsetX = (frameWidth * 0.5f - viewport.translate.x) / viewport.scale.x;
                    const float scaleY = frameHeight * 0.5f / viewport.scale.y, offsetY = (viewport.translate.y - frameHeight * 0.5f) / viewport.scale.y;
                    for (int r = 0; r < 4; r++) {
                        eyeProj[r * 4 + 0] = eyeProj[r * 4 + 0] * scaleX + eyeProj[r * 4 + 3] * offsetX;
                        eyeProj[r * 4 + 1] = eyeProj[r * 4 + 1] * scaleY + eyeProj[r * 4 + 3] * offsetY;
                    }
                }

                if (!drawData.vrFlatSkyTransforms.empty() && (proj.transformsIndex == drawData.vrFlatSkyProjection)) {
                    drawData.vrFlatSkyMatrixValid = gameFromEye(drawData.viewTransforms[proj.transformsIndex], drawData.projTransforms[proj.transformsIndex], eyeView, eyeProj, fog, drawData.vrFlatSkyMatrix);
                }

                drawData.modViewProjFogRemaps[proj.transformsIndex] = interop::float2(fog.a, fog.b);
                for (int r = 0; r < 4; r++) {
                    for (int c = 0; c < 4; c++) {
                        viewMatrix[r][c] = eyeView[r * 4 + c];
                        projMatrix[r][c] = eyeProj[r * 4 + c];
                    }
                }

                prevViewTransform = viewMatrix;
                prevProjTransform = projMatrix;

                // The billboards' viewpoint, from the same pose as this eye's view.
                const VrBillboardGroup *billboardGroups = nullptr;
                if (vrHost->billboardGroups(&billboardGroups) > 0) {
                    const uint32_t groupIndex = drawData.viewProjTransformGroups[proj.transformsIndex];
                    const uint32_t matrixId = drawData.transformGroups[groupIndex].matrixId;
                    const uint32_t rank = ((p.vrCameraGroups[0] != 0) && (matrixId == p.vrCameraGroups[0])) ? 2 : 1;
                    float point[3];
                    if ((rank > drawData.vrBillboardViewpointRank) && vrHost->billboardViewpoint(uint32_t(p.vrEye), point)) {
                        drawData.vrBillboardViewpointRank = rank;
                        drawData.vrBillboardViewpoint[0] = point[0];
                        drawData.vrBillboardViewpoint[1] = point[1];
                        drawData.vrBillboardViewpoint[2] = point[2];
                        const hlslpp::float4x4 gameCamera = hlslpp::inverse(drawData.viewTransforms[proj.transformsIndex]);
                        drawData.vrBillboardGameViewpoint[0] = gameCamera[3][0];
                        drawData.vrBillboardGameViewpoint[1] = gameCamera[3][1];
                        drawData.vrBillboardGameViewpoint[2] = gameCamera[3][2];
                        drawData.vrBillboardGameBack[0] = gameCamera[2][0];
                        drawData.vrBillboardGameBack[1] = gameCamera[2][1];
                        drawData.vrBillboardGameBack[2] = gameCamera[2][2];
                    }
                }
            }
#       endif

#       if RT64_VR
            if (vrLogPass) {
                const uint32_t groupIndex = drawData.viewProjTransformGroups[proj.transformsIndex];
                const uint32_t matrixId = drawData.transformGroups[groupIndex].matrixId;
                const hlslpp::float4x4 gameCamera = hlslpp::inverse(drawData.viewTransforms[proj.transformsIndex]);
                const hlslpp::float4x4 shownCamera = hlslpp::inverse(hlslpp::float4x4(viewMatrix));
                const bool camera = (vrHost != nullptr) && isVrCamera(workload, fbPair, proj, p.vrMainColorAddress, p.vrCameraGroups);
                printf("[vr-proj]  scene %zu w %u t %u fb %08X %s group %08X%s: game fwd %.3f %.3f %.3f shown fwd %.3f %.3f %.3f pos %.1f %.1f %.1f\n", sceneIndex,
                    sceneProj.workloadIndex, proj.transformsIndex, fbPair.colorImage.address, (proj.type == Projection::Type::Perspective) ? "persp" : "ortho", matrixId,
                    camera ? " EYE CAMERA" : "", -float(gameCamera[2][0]), -float(gameCamera[2][1]), -float(gameCamera[2][2]),
                    -float(shownCamera[2][0]), -float(shownCamera[2][1]), -float(shownCamera[2][2]), float(shownCamera[3][0]), float(shownCamera[3][1]), float(shownCamera[3][2]));
            }
#       endif

            viewProjMatrix = hlslpp::mul(viewMatrix, projMatrix);

            interop::float4x4 &prevViewProjTransform = drawData.prevViewProjTransforms[proj.transformsIndex];
            prevViewProjTransform = hlslpp::mul(prevViewTransform, prevProjTransform);
        }
    }

#if RT64_VR
    bool ProjectionProcessor::vrFillsFrame(const FixedRect &rect, const FixedRect &frame) {
        if (rect.isNull() || frame.isNull()) {
            return false;
        }

        const FixedRect covered = rect.intersection(frame);
        return !covered.isNull() && (covered.width(false, true) * 10 >= frame.width(false, true) * 9) && (covered.height(false, true) * 10 >= frame.height(false, true) * 9);
    }

    bool ProjectionProcessor::isVrCamera(const Workload &workload, const RT64::FramebufferPair &fbPair, const Projection &proj, uint32_t mainColorAddress, const uint32_t cameraGroups[2]) {
        if ((proj.type != Projection::Type::Perspective) || (fbPair.colorImage.address != mainColorAddress)) {
            return false;
        }

        const std::vector<uint8_t> &ownViews = workload.drawData.vrOwnViews;
        if ((proj.transformsIndex < ownViews.size()) && (ownViews[proj.transformsIndex] != 0)) {
            return false;
        }

        if ((cameraGroups[0] == 0) && (cameraGroups[1] == 0)) {
            return true;
        }

        const uint32_t groupIndex = workload.drawData.viewProjTransformGroups[proj.transformsIndex];
        const uint32_t matrixId = workload.drawData.transformGroups[groupIndex].matrixId;
        return ((cameraGroups[0] != 0) && (matrixId == cameraGroups[0])) || ((cameraGroups[1] != 0) && (matrixId == cameraGroups[1]));
    }
#endif

    void ProjectionProcessor::upload(const ProcessParams &p) {
        uploads.clear();

        for (uint32_t w : p.curFrame->workloads) {
            Workload &workload = p.workloadQueue->workloads[w];
            const DrawData &drawData = workload.drawData;
            DrawBuffers &drawBuffers = workload.drawBuffers;
            std::pair<size_t, size_t> uploadRange = { 0, drawData.viewProjTransforms.size() };
            uploads.emplace_back(BufferUploader::Upload{ drawData.modViewProjTransforms.data(), uploadRange, sizeof(interop::float4x4), RenderBufferFlag::STORAGE, { }, &drawBuffers.viewProjTransformsBuffer });
#       if RT64_VR
            uploads.emplace_back(BufferUploader::Upload{ drawData.modViewProjFogRemaps.data(), uploadRange, sizeof(interop::float2), RenderBufferFlag::STORAGE, { }, &drawBuffers.viewProjFogRemapsBuffer });
#       endif
        }

        bufferUploader->submit(p.worker, uploads);
#   if RT64_VR
        if (vrLogPass) {
            vrLogPass = false;
            fflush(stdout);
        }
#   endif
    }
};
