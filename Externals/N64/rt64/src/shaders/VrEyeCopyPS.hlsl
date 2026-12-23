//
// RT64
//
// VR eye copy (rt64_vr.h): the finished eye image drawn 1:1 into the host's swapchain image
// through a view of the same encoding, so the bits are copied unchanged. On Adreno a draw is
// several times cheaper than vkCmdCopyImage between the two images (UNORM to sRGB, both
// compressed). Compiled only with RT64_VR.
//

Texture2D<float4> gSource : register(t1);

float4 PSMain(in float4 pos : SV_Position) : SV_TARGET {
    return gSource.Load(int3(int2(pos.xy), 0));
}
