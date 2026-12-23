//
// RT64
//
// VR eye copy with a phosphor mask (rt64_vr.h, eyeOverlay): the eye image drawn into the host's
// swapchain image as VrEyeCopyPS does, through red, green and blue stripes and scanlines. The
// mask is read from the direction a pixel looks in, in the room, so both eyes see the same
// stripe the same way (it sits infinitely far off and fuses) and it stays put when the head
// turns, like the glass of a tube. Compiled only with RT64_VR.
//

struct VrEyePhosphorCB {
    float4 room0;   // room-from-eye rotation, row 0; w = tangent of the left edge
    float4 room1;   // row 1; w = tangent of the right edge
    float4 room2;   // row 2; w = tangent of the top edge
    float4 shape;   // tangent of the bottom edge, triads a radian, scanlines a unit of tan(elevation), strength
    float4 target;  // 1 / width, 1 / height, gain at full strength, scanline depth
};

[[vk::push_constant]] ConstantBuffer<VrEyePhosphorCB> gConstants : register(b0);

Texture2D<float4> gSource : register(t1);

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    float4 color = gSource.Load(int3(int2(pos.xy), 0));
    float2 uv = pos.xy * gConstants.target.xy;
    float3 eyeDir = float3(lerp(gConstants.room0.w, gConstants.room1.w, uv.x), lerp(gConstants.room2.w, gConstants.shape.x, uv.y), -1.0f);
    float3 dir = float3(dot(gConstants.room0.xyz, eyeDir), dot(gConstants.room1.xyz, eyeDir), dot(gConstants.room2.xyz, eyeDir));

    // A tube wrapped round the room: stripes by heading, scanlines by height on the cylinder.
    float heading = atan2(dir.x, -dir.z);
    float height = dir.y * rsqrt(max(dir.x * dir.x + dir.z * dir.z, 1e-6f));
    float3 stripe = 0.5f + 0.5f * cos(6.2831853f * (heading * gConstants.shape.y - float3(0.0f, 1.0f, 2.0f) / 3.0f));
    float scan = 0.5f + 0.5f * cos(6.2831853f * height * gConstants.shape.z);
    float3 mask = stripe * lerp(1.0f, scan, gConstants.target.w) * gConstants.target.z;

    // The image is gamma encoded and written as it is; the square root stands in for the
    // encoding, so the mask scales light, not code values.
    float3 factor = sqrt(lerp(float3(1.0f, 1.0f, 1.0f), mask, gConstants.shape.w));
    return float4(saturate(color.rgb * factor), color.a);
}
