//
// RT64
//

#include "shared/rt64_other_mode.h"
#include "shared/rt64_raster_params.h"
#include "shared/rt64_render_flags.h"

#include "FbRendererCommon.hlsli"
#include "Library.hlsli"
#ifdef RT64_VR_SHADERS
#include "shared/rt64_projection_fog.h"
#endif

[[vk::push_constant]] ConstantBuffer<RasterParams> gConstants : register(b0, space0);

LIBRARY_EXPORT void RasterVS(const RenderParams rp, in float4 iPosition, in float2 iUV, in float4 iColor, out float4 oPosition, out float2 oUV, out float4 oSmoothColor, out float4 oFlatColor) {
    float4 ndcPos = iPosition;
    
    // Skip any sort of transformation on the coordinates when rendering rects.
    if (!renderFlagRect(rp.flags)) {
        ndcPos.xy -= float2(FbParams.resolution / 2);
        ndcPos.xy /= float2(FbParams.resolution.x / 2.0f, FbParams.resolution.y / -2.0f);
        ndcPos.xyz *= ndcPos.w;
    }
    
    // Apply screen scale and offset.
    ndcPos.xy = (ndcPos.xy * gConstants.screenScale) + gConstants.screenOffset * ndcPos.w;
    
    // Output a fixed depth value for the entire triangle.
    const OtherMode otherMode = { rp.omL, rp.omH };
    const bool copyMode = (otherMode.cycleType() == G_CYC_COPY);
    const bool zSourcePrim = (otherMode.zSource() == G_ZS_PRIM);
    if (!copyMode && zSourcePrim) {
        const uint instanceIndex = instanceRenderIndices[gConstants.renderIndex].instanceIndex;
#ifdef RT64_VR_SHADERS
        const float depth = projectionEyeDepth(instanceRDPParams[instanceIndex].primDepth.x, gConstants.vrDepthRemap.x, gConstants.vrDepthRemap.y);
        ndcPos.z = depth * ndcPos.w;
#else
        ndcPos.z = instanceRDPParams[instanceIndex].primDepth.x * ndcPos.w;
#endif
    }

    oPosition = ndcPos;
    oUV = iUV;
    oSmoothColor = iColor;
    oFlatColor = iColor;
}

#if defined(DYNAMIC_RENDER_PARAMS)
RenderParams getRenderParams() {
    uint instanceIndex = instanceRenderIndices[gConstants.renderIndex].instanceIndex;
    return DynamicRenderParams[instanceIndex];
}
#elif defined(SPEC_CONSTANT_RENDER_PARAMS)
#   include "RenderParamsSpecConstants.hlsli"
#endif

#if defined(DYNAMIC_RENDER_PARAMS) || defined(SPEC_CONSTANT_RENDER_PARAMS)
void VSMain(
    in float4 iPosition : POSITION
    , in float2 iUV : TEXCOORD
    , in float4 iColor : COLOR
    , out float4 oPosition : SV_POSITION
    , out float2 oUV : TEXCOORD
    , out float4 oSmoothColor : COLOR0
#if defined(DYNAMIC_RENDER_PARAMS) || defined(VERTEX_FLAT_COLOR)
    , out float4 oFlatColor : COLOR1
#endif
#if defined(RT64_VR_SHADERS) && defined(SPEC_CONSTANT_RENDER_PARAMS)
    , out float oClipDistance : SV_ClipDistance0
#endif
)
{
#if !defined(DYNAMIC_RENDER_PARAMS) && !defined(VERTEX_FLAT_COLOR)
    float4 oFlatColor;
#endif
    const RenderParams rp = getRenderParams();
    RasterVS(rp, iPosition, iUV, iColor, oPosition, oUV, oSmoothColor, oFlatColor);
#if defined(RT64_VR_SHADERS) && defined(SPEC_CONSTANT_RENDER_PARAMS)
    // The pixel shader's F3D far clip (RasterPS.hlsl) as a clip plane: z/w <= MaxDepth. The
    // pipeline clips below zero (or clamps for no-nearclipping draws).
    const OtherMode otherMode = { rp.omL, rp.omH };
    const bool zSourcePrim = (otherMode.zSource() == G_ZS_PRIM);
    const float gameMaxDepth = (!renderFlagRect(rp.flags) && !zSourcePrim) ? (1022.0f / 1024.0f) : 1.0f;
    const float MaxDepth = projectionEyeDepth(gameMaxDepth, gConstants.vrDepthRemap.x, gConstants.vrDepthRemap.y);
    oClipDistance = MaxDepth * oPosition.w - oPosition.z;
#endif
}
#endif
