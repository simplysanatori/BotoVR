//
// RT64
//
// VR backdrop (rt64_vr_hud.h, VrBackdrop): the game's 2D picture behind the world, seen from an eye
// at infinity. It goes on beyond its sides mirrored, by angle, all the way round. Above and below, its
// edge row fades into one soft colour. Compiled only with RT64_VR.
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
    // The game's own view: the frame's place straight ahead, and how far a tangent moves it.
    float4 lens;
};

[[vk::push_constant]] ConstantBuffer<BackdropCB> gConstants : register(b0);
Texture2D<float4> gSource : register(t1);

static const float HalfPi = 1.57079633f;
static const uint Taps = 16;

float3 picture(float x, float y) {
    // Mirrored repeat across.
    const float width = max(gConstants.clampRect.z - gConstants.clampRect.x, 1.0f);
    const float along = frac((x - gConstants.clampRect.x) / (2.0f * width)) * 2.0f * width;
    const float2 texel = float2(gConstants.clampRect.x + (along > width ? 2.0f * width - along : along), clamp(y, gConstants.clampRect.y, gConstants.clampRect.w)) - 0.5f;
    const int2 corner = int2(floor(texel));
    const float2 part = texel - float2(corner);
    const float3 top = lerp(gSource.Load(int3(corner, 0)).rgb, gSource.Load(int3(corner + int2(1, 0), 0)).rgb, part.x);
    const float3 bottom = lerp(gSource.Load(int3(corner + int2(0, 1), 0)).rgb, gSource.Load(int3(corner + int2(1, 1), 0)).rgb, part.x);
    return lerp(top, bottom, part.y);
}

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    const float2 place = pos.xy / gConstants.size.xy;
    const float3 seen = place.x * gConstants.rowX.xyz + place.y * gConstants.rowY.xyz + gConstants.rowOne.xyz;

    // The direction in the game camera's space: right, down, ahead.
    const float3 direction = float3((seen.xy - gConstants.lens.xy * seen.z) / gConstants.lens.zw, seen.z);
    const float2 edgeX = (gConstants.clampRect.xz / gConstants.size.z - gConstants.lens.x) / gConstants.lens.z;
    const float yaw = atan2(direction.x, direction.z);
    const float2 sides = atan(float2(min(edgeX.x, edgeX.y), max(edgeX.x, edgeX.y)));

    // Within the picture the tangent moves it. Beyond a side the angle does, as fast as at the edge.
    const float side = clamp(yaw, sides.x, sides.y);
    const float across = tan(side) + (yaw - side) / (cos(side) * cos(side));
    const float level = max(length(direction.xz), 1e-6f);
    const float down = direction.y / (level * cos(side));
    const float2 pixel = (gConstants.lens.xy + float2(across, down) * gConstants.lens.zw) * gConstants.size.zw;
    if ((pixel.y >= gConstants.clampRect.y) && (pixel.y <= gConstants.clampRect.w)) {
        return float4(picture(pixel.x, pixel.y), 1.0f);
    }

    // Straight up and down every side meets, so the spread grows to the whole width there.
    const float edgeY = ((pixel.y < gConstants.clampRect.y ? gConstants.clampRect.y : gConstants.clampRect.w) / gConstants.size.w - gConstants.lens.y) / gConstants.lens.w;
    const float edgePitch = abs(atan(edgeY * cos(side)));
    const float beyond = saturate((abs(atan2(direction.y, level)) - edgePitch) / max(HalfPi - edgePitch, 1e-3f));
    const float spread = beyond * (2.0f - beyond) * (gConstants.clampRect.z - gConstants.clampRect.x);
    float3 sum = 0.0f;
    for (uint i = 0; i < Taps; i++) {
        sum += picture(pixel.x + ((float(i) + 0.5f) / float(Taps) - 0.5f) * spread, pixel.y);
    }

    return float4(sum / float(Taps), 1.0f);
}
