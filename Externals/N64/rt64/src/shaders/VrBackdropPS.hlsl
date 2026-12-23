//
// RT64
//
// VR backdrop (rt64_vr_hud.h, VrBackdrop): the game's 2D picture behind the world, seen from an eye
// at infinity. Beyond the picture's edges its edge colours go on. Compiled only with RT64_VR.
//

struct BackdropCB {
    // From a place in the eye's image (x, y, 1; 0..1) to the one in the game's frame (times the
    // last): one row for each.
    float4 rowX;
    float4 rowY;
    float4 rowOne;
    // The first and last pixel centres of the picture.
    float4 clampRect;
    // The eye's image, and the game's frame in the picture's image, in pixels.
    float4 size;
};

[[vk::push_constant]] ConstantBuffer<BackdropCB> gConstants : register(b0);
Texture2D<float4> gSource : register(t1);

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    const float2 place = pos.xy / gConstants.size.xy;
    const float3 seen = place.x * gConstants.rowX.xyz + place.y * gConstants.rowY.xyz + gConstants.rowOne.xyz;
    // Behind the picture's plane: the edge it is nearest to.
    const float2 frame = seen.z > 1e-4f ? seen.xy / seen.z : 0.5f + (seen.xy - 0.5f * seen.z) * 1e4f;
    const float2 texel = clamp(frame * gConstants.size.zw, gConstants.clampRect.xy, gConstants.clampRect.zw) - 0.5f;
    const int2 corner = int2(floor(texel));
    const float2 part = texel - float2(corner);
    const float4 top = lerp(gSource.Load(int3(corner, 0)), gSource.Load(int3(corner + int2(1, 0), 0)), part.x);
    const float4 bottom = lerp(gSource.Load(int3(corner + int2(0, 1), 0)), gSource.Load(int3(corner + int2(1, 1), 0)), part.x);
    return float4(lerp(top, bottom, part.y).rgb, 1.0f);
}
