//
// RT64
//
// VR hidden-area mask: black where the lenses show nothing. Compiled only with RT64_VR.
//

float4 PSMain() : SV_TARGET {
    return float4(0.0f, 0.0f, 0.0f, 1.0f);
}
