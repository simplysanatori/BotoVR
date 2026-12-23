//
// RT64
//

#include "rt64_vr_hud.h"

#include <cstdlib>

#include "shaders/FullScreenVS.hlsl.spirv.h"
#include "shaders/VrHudSolvePS.hlsl.spirv.h"
#include "shaders/VrEyeCopyPS.hlsl.spirv.h"
#include "shaders/VrEyePhosphorPS.hlsl.spirv.h"
#include "shaders/VrMaskVS.hlsl.spirv.h"
#include "shaders/VrMaskPS.hlsl.spirv.h"
#include "shaders/VrBackdropPS.hlsl.spirv.h"

#include <cstring>

namespace RT64 {
    bool VrEyeCopier::setup(RenderDevice *device) {
        VrEyeCopyDescriptorSet layoutSet;
        RenderPipelineLayoutBuilder layoutBuilder;
        layoutBuilder.begin();
        layoutBuilder.addDescriptorSet(layoutSet);
        layoutBuilder.end();
        pipelineLayout = layoutBuilder.create(device);

        std::unique_ptr<RenderShader> vertexShader = device->createShader(FullScreenVSBlobSPIRV, sizeof(FullScreenVSBlobSPIRV), "VSMain", RenderShaderFormat::SPIRV);
        std::unique_ptr<RenderShader> pixelShader = device->createShader(VrEyeCopyPSBlobSPIRV, sizeof(VrEyeCopyPSBlobSPIRV), "PSMain", RenderShaderFormat::SPIRV);
        RenderGraphicsPipelineDesc pipelineDesc;
        pipelineDesc.pipelineLayout = pipelineLayout.get();
        pipelineDesc.renderTargetBlend[0] = RenderBlendDesc::Copy();
        pipelineDesc.renderTargetFormat[0] = RenderFormat::R8G8B8A8_UNORM;
        pipelineDesc.renderTargetCount = 1;
        pipelineDesc.vertexShader = vertexShader.get();
        pipelineDesc.pixelShader = pixelShader.get();
        pipeline = device->createGraphicsPipeline(pipelineDesc);

        // The same draw through the phosphor mask, with the mask's constants pushed.
        RenderPipelineLayoutBuilder phosphorBuilder;
        phosphorBuilder.begin();
        phosphorBuilder.addPushConstant(0, 0, sizeof(VrEyeOverlay), RenderShaderStageFlag::PIXEL);
        phosphorBuilder.addDescriptorSet(layoutSet);
        phosphorBuilder.end();
        phosphorLayout = phosphorBuilder.create(device);
        std::unique_ptr<RenderShader> phosphorShader = device->createShader(VrEyePhosphorPSBlobSPIRV, sizeof(VrEyePhosphorPSBlobSPIRV), "PSMain", RenderShaderFormat::SPIRV);
        pipelineDesc.pipelineLayout = phosphorLayout.get();
        pipelineDesc.pixelShader = phosphorShader.get();
        phosphorPipeline = device->createGraphicsPipeline(pipelineDesc);
        for (uint32_t eye = 0; eye < 2; eye++) {

            descriptorSets[eye] = std::make_unique<VrEyeCopyDescriptorSet>(device);
        }

        return (pipeline != nullptr);
    }

    void VrEyeCopier::record(RenderCommandList *commandList, uint32_t eye, RenderTexture *source, RenderFramebuffer *dst, uint32_t width, uint32_t height, const VrEyeOverlay *overlay) {
        if ((pipeline == nullptr) || (dst == nullptr) || (source == nullptr) || (eye > 1)) {
            return;
        }

        if (source != boundSource[eye]) {
            // The workload thread waits for every submission it makes, so the set is idle here.
            descriptorSets[eye]->setTexture(descriptorSets[eye]->gSource, source, RenderTextureLayout::SHADER_READ);
            boundSource[eye] = source;
        }

        commandList->setFramebuffer(dst);
        if ((overlay != nullptr) && (phosphorPipeline != nullptr)) {
            commandList->setPipeline(phosphorPipeline.get());
            commandList->setGraphicsPipelineLayout(phosphorLayout.get());
            commandList->setGraphicsPushConstants(0, overlay);
        }
        else {
            commandList->setPipeline(pipeline.get());
            commandList->setGraphicsPipelineLayout(pipelineLayout.get());
        }

        commandList->setGraphicsDescriptorSet(descriptorSets[eye]->get(), 0);
        commandList->setViewports(RenderViewport(0.0f, 0.0f, float(width), float(height)));
        commandList->setScissors(RenderRect(0, 0, int32_t(width), int32_t(height)));
        commandList->setVertexBuffers(0, nullptr, 0, nullptr);
        commandList->drawInstanced(3, 1, 0, 0);
        commandList->setFramebuffer(nullptr);
    }

    bool VrHiddenMask::setup(RenderDevice *device) {
        this->device = device;
        RenderPipelineLayoutBuilder layoutBuilder;
        layoutBuilder.begin(false, true);
        layoutBuilder.end();
        pipelineLayout = layoutBuilder.create(device);

        static const RenderInputSlot slots[] = { RenderInputSlot(0, sizeof(float) * 2) };
        static const RenderInputElement elements[] = { RenderInputElement("POSITION", 0, 0, RenderFormat::R32G32_FLOAT, 0, 0) };
        std::unique_ptr<RenderShader> vertexShader = device->createShader(VrMaskVSBlobSPIRV, sizeof(VrMaskVSBlobSPIRV), "VSMain", RenderShaderFormat::SPIRV);
        std::unique_ptr<RenderShader> pixelShader = device->createShader(VrMaskPSBlobSPIRV, sizeof(VrMaskPSBlobSPIRV), "PSMain", RenderShaderFormat::SPIRV);
        RenderGraphicsPipelineDesc pipelineDesc;
        pipelineDesc.pipelineLayout = pipelineLayout.get();
        pipelineDesc.renderTargetBlend[0] = RenderBlendDesc::Copy();
        pipelineDesc.renderTargetFormat[0] = RenderFormat::R8G8B8A8_UNORM;
        pipelineDesc.renderTargetCount = 1;
        // The scene's own direction (LESS), so the driver's low-resolution Z stays usable.
        pipelineDesc.depthEnabled = true;
        pipelineDesc.depthWriteEnabled = true;
        pipelineDesc.depthFunction = RenderComparisonFunction::LESS;
        pipelineDesc.depthTargetFormat = RenderFormat::D32_FLOAT;
        pipelineDesc.inputSlots = slots;
        pipelineDesc.inputSlotsCount = 1;
        pipelineDesc.inputElements = elements;
        pipelineDesc.inputElementsCount = 1;
        pipelineDesc.primitiveTopology = RenderPrimitiveTopology::TRIANGLE_LIST;
        pipelineDesc.vertexShader = vertexShader.get();
        pipelineDesc.pixelShader = pixelShader.get();
        pipeline = device->createGraphicsPipeline(pipelineDesc);
        return (pipeline != nullptr);
    }

    void VrHiddenMask::record(RenderCommandList *commandList, uint32_t eye, const float *ndcXY, uint32_t vertexCount, const RenderFramebuffer *framebuffer, uint32_t width, uint32_t height) {
        if ((pipeline == nullptr) || (eye > 1) || (ndcXY == nullptr) || (vertexCount < 3) || (framebuffer == nullptr)) {
            return;
        }

        // One buffer an eye, rewritten each pass: the workload thread has waited for the eye's
        // previous pass before recording it again.
        if ((vertexBuffers[eye] == nullptr) || (vertexCapacity[eye] < vertexCount)) {
            vertexCapacity[eye] = std::max(vertexCount, 256U);
            vertexBuffers[eye] = device->createBuffer(RenderBufferDesc::VertexBuffer(uint64_t(vertexCapacity[eye]) * sizeof(float) * 2, RenderHeapType::UPLOAD));
        }

        void *mapped = vertexBuffers[eye]->map();
        if (mapped == nullptr) {
            return;
        }

        memcpy(mapped, ndcXY, size_t(vertexCount) * sizeof(float) * 2);
        vertexBuffers[eye]->unmap();

        const RenderVertexBufferView view(vertexBuffers[eye].get(), uint32_t(vertexCount * sizeof(float) * 2));
        const RenderInputSlot slot(0, sizeof(float) * 2);
        commandList->setFramebuffer(framebuffer);
        commandList->setPipeline(pipeline.get());
        commandList->setGraphicsPipelineLayout(pipelineLayout.get());
        commandList->setViewports(RenderViewport(0.0f, 0.0f, float(width), float(height)));
        commandList->setScissors(RenderRect(0, 0, int32_t(width), int32_t(height)));
        commandList->setVertexBuffers(0, &view, 1, &slot);
        commandList->drawInstanced(vertexCount, 1, 0, 0);
        commandList->setFramebuffer(nullptr);
    }

    bool VrBackdrop::setup(RenderDevice *device) {
        VrEyeCopyDescriptorSet layoutSet;
        RenderPipelineLayoutBuilder layoutBuilder;
        layoutBuilder.begin();
        layoutBuilder.addPushConstant(0, 0, sizeof(Constants), RenderShaderStageFlag::PIXEL);
        layoutBuilder.addDescriptorSet(layoutSet);
        layoutBuilder.end();
        pipelineLayout = layoutBuilder.create(device);

        std::unique_ptr<RenderShader> vertexShader = device->createShader(FullScreenVSBlobSPIRV, sizeof(FullScreenVSBlobSPIRV), "VSMain", RenderShaderFormat::SPIRV);
        std::unique_ptr<RenderShader> pixelShader = device->createShader(VrBackdropPSBlobSPIRV, sizeof(VrBackdropPSBlobSPIRV), "PSMain", RenderShaderFormat::SPIRV);
        RenderGraphicsPipelineDesc pipelineDesc;
        pipelineDesc.pipelineLayout = pipelineLayout.get();
        pipelineDesc.renderTargetBlend[0] = RenderBlendDesc::Copy();
        pipelineDesc.renderTargetFormat[0] = RenderFormat::R8G8B8A8_UNORM;
        pipelineDesc.renderTargetCount = 1;
        pipelineDesc.depthTargetFormat = RenderFormat::D32_FLOAT;
        pipelineDesc.vertexShader = vertexShader.get();
        pipelineDesc.pixelShader = pixelShader.get();
        pipeline = device->createGraphicsPipeline(pipelineDesc);
        for (auto &descriptorSet : descriptorSets) {
            descriptorSet = std::make_unique<VrEyeCopyDescriptorSet>(device);
        }

        return (pipeline != nullptr);
    }

    void VrBackdrop::record(RenderCommandList *commandList, uint32_t eye, RenderTexture *source, const RenderFramebuffer *dst, const Constants &constants, uint32_t width, uint32_t height) {
        if (source != boundSource[eye]) {
            // As in VrHudSolver: the set is idle whenever the source changes.
            descriptorSets[eye]->setTexture(descriptorSets[eye]->gSource, source, RenderTextureLayout::SHADER_READ);
            boundSource[eye] = source;
        }

        commandList->setFramebuffer(dst);
        commandList->setPipeline(pipeline.get());
        commandList->setGraphicsPipelineLayout(pipelineLayout.get());
        commandList->setGraphicsDescriptorSet(descriptorSets[eye]->get(), 0);
        commandList->setGraphicsPushConstants(0, &constants);
        commandList->setViewports(RenderViewport(0.0f, 0.0f, float(width), float(height)));
        commandList->setScissors(RenderRect(0, 0, int32_t(width), int32_t(height)));
        commandList->setVertexBuffers(0, nullptr, 0, nullptr);
        commandList->drawInstanced(3, 1, 0, 0);
        commandList->setFramebuffer(nullptr);
    }

    bool VrHudSolver::setup(RenderDevice *device) {
        VrHudSolveDescriptorSet layoutSet;
        RenderPipelineLayoutBuilder layoutBuilder;
        layoutBuilder.begin();
        layoutBuilder.addPushConstant(0, 0, sizeof(uint32_t) * 3, RenderShaderStageFlag::PIXEL);
        layoutBuilder.addDescriptorSet(layoutSet);
        layoutBuilder.end();
        pipelineLayout = layoutBuilder.create(device);

        std::unique_ptr<RenderShader> vertexShader = device->createShader(FullScreenVSBlobSPIRV, sizeof(FullScreenVSBlobSPIRV), "VSMain", RenderShaderFormat::SPIRV);
        std::unique_ptr<RenderShader> pixelShader = device->createShader(VrHudSolvePSBlobSPIRV, sizeof(VrHudSolvePSBlobSPIRV), "PSMain", RenderShaderFormat::SPIRV);
        RenderGraphicsPipelineDesc pipelineDesc;
        pipelineDesc.pipelineLayout = pipelineLayout.get();
        pipelineDesc.renderTargetBlend[0] = RenderBlendDesc::Copy();
        pipelineDesc.renderTargetFormat[0] = RenderFormat::R8G8B8A8_UNORM;
        pipelineDesc.renderTargetCount = 1;
        pipelineDesc.vertexShader = vertexShader.get();
        pipelineDesc.pixelShader = pixelShader.get();
        pipeline = device->createGraphicsPipeline(pipelineDesc);
        descriptorSet = std::make_unique<VrHudSolveDescriptorSet>(device);
        return (pipeline != nullptr);
    }

    void VrHudSolver::record(RenderCommandList *commandList, RenderTexture *black, RenderTexture *white, uint32_t srcWidth, uint32_t srcHeight,
        RenderFramebuffer *dst, uint32_t dstWidth, uint32_t dstHeight)
    {
        if ((pipeline == nullptr) || (dst == nullptr)) {
            return;
        }

        if ((black != boundBlack) || (white != boundWhite)) {
            // Descriptor writes must not race a submission still using the set: the workload
            // thread waits for every submission it makes, so the set is idle here.
            descriptorSet->setTexture(descriptorSet->gBlack, black, RenderTextureLayout::SHADER_READ);
            descriptorSet->setTexture(descriptorSet->gWhite, white, RenderTextureLayout::SHADER_READ);
            boundBlack = black;
            boundWhite = white;
        }

        static const bool debugSplit = (getenv("RT64_VR_HUD_DEBUG") != nullptr);
        const uint32_t size[3] = { srcWidth, srcHeight, debugSplit ? 1U : 0U };
        commandList->setFramebuffer(dst);
        commandList->setPipeline(pipeline.get());
        commandList->setGraphicsPipelineLayout(pipelineLayout.get());
        commandList->setGraphicsDescriptorSet(descriptorSet->get(), 0);
        commandList->setGraphicsPushConstants(0, size);
        commandList->setViewports(RenderViewport(0.0f, 0.0f, float(dstWidth), float(dstHeight)));
        commandList->setScissors(RenderRect(0, 0, int32_t(dstWidth), int32_t(dstHeight)));
        commandList->setVertexBuffers(0, nullptr, 0, nullptr);
        commandList->drawInstanced(3, 1, 0, 0);
        commandList->setFramebuffer(nullptr);
    }
};
