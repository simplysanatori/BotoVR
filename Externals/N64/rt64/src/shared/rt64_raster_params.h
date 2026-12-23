//
// RT64
//

#pragma once

#include "shared/rt64_hlsl.h"

#ifdef HLSL_CPU
namespace interop {
#endif
    struct RasterParams {
        uint renderIndex;
        uint3 padding;
        float2 screenScale;
        float2 screenOffset;
#if (defined(HLSL_CPU) && RT64_VR) || defined(RT64_VR_SHADERS)
        // game screen depth = a * eye screen depth + b. Identity for flat/raw/2D calls.
        float2 vrDepthRemap;
#endif
    };
#ifdef HLSL_CPU
};
#endif
