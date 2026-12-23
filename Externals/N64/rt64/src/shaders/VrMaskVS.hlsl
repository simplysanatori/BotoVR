//
// RT64
//
// VR hidden-area mask (rt64_vr.h, hiddenMesh): the headset's hidden triangles, already in
// normalized device coordinates, drawn at the near plane before the eye's scene so that every
// depth-tested draw skips those pixels. Compiled only with RT64_VR.
//

void VSMain(in float2 iPosition : POSITION, out float4 oPosition : SV_Position) {
    oPosition = float4(iPosition, 0.0f, 1.0f);
}
