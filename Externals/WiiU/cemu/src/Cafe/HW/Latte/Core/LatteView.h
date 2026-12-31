#pragma once
#include "Cafe/HW/Latte/Core/LatteConst.h"

class LatteTexture;
class LatteTextureView;

// Two-view rendering: a picture for each eye. The left view is the guest's own, the right one is drawn next
// to it. From Crementif's Cemu (branch bettervr), where a mod says what the right view is. Here the host
// does, for any game: a vertex moves sideways by its depth.

enum class LatteViewMode : uint32
{
	Off, // one picture
	Geometry, // the scene is drawn for each eye
	Depth, // the finished picture is moved by its depth buffer
};

struct LatteViewScreen
{
	LatteViewMode mode{ LatteViewMode::Off };
	float shift[2]{}; // of each eye's picture at infinity, in clip space (left, right)
	float distance{}; // how far away the screen is, in distances to the nearest thing in the picture
	bool operator==(const LatteViewScreen&) const = default;
};
// any thread, used from the next frame on
void LatteView_SetScreen(const LatteViewScreen& screen);
// GPU thread, between two frames
void LatteView_BeginFrame();
const LatteViewScreen& LatteView_GetScreen();
bool LatteView_IsStereo(); // any but Off

// Has to be set before the game starts: its shaders are made for it. Without it there's only Off
void LatteView_SetRequested(bool requested);
bool LatteView_IsRequested();
// if a draw can go to both views at once
bool LatteView_UsesMultiview(bool withGeometryShader);

// has the shape of a screen, so the game's scene is drawn in it. Shadow maps, cube maps and the like don't
bool LatteView_IsSceneSize(sint32 width, sint32 height);

// right view siblings, the right view reads the texture itself until it writes its own
LatteTexture* LatteView_GetOrCreateSibling(LatteTexture* texture);
sint32 LatteView_GetSiblingSlice(LatteTexture* texture, sint32 sliceIndex);
void LatteView_BeginRenderTargetCreation();
void LatteView_EndRenderTargetCreation();
bool LatteView_CreatesViewLayer(Latte::E_DIM dim, uint32 depth);
bool LatteView_SupportsViewLayer(Latte::E_DIM dim, uint32 depth);
bool LatteView_LacksViewLayer(LatteTexture* texture);
void LatteView_DeleteSibling(LatteTexture* texture);
// Mode Depth makes the right picture new in every frame, so one of an earlier frame doesn't count. It can still
// be shown, as long as nothing else was drawn to the texture
void LatteView_DropOldSibling(LatteTexture* texture);
bool LatteView_HasRightPicture(LatteTexture* texture, sint32 sliceIndex, sint32 mipIndex);
bool LatteView_IsSiblingValid(LatteTexture* texture, sint32 sliceIndex, sint32 mipIndex);
void LatteView_SetSiblingValid(LatteTexture* texture, sint32 sliceIndex, sint32 mipIndex, bool isValid);
void LatteView_SeedSibling(LatteTexture* texture, sint32 sliceIndex, sint32 mipIndex);
bool LatteView_HasValidSiblingInRange(LatteTexture* texture, sint32 firstSlice, sint32 numSlice, sint32 firstMip, sint32 numMip);
uint32 LatteView_GetSiblingEpoch();
// returns the texture that has to be cleared as well, if any
LatteTexture* LatteView_OnTextureClear(LatteTexture* texture, sint32 sliceIndex, sint32 mipIndex);
bool LatteView_OnTextureCopy(LatteTexture* src, sint32 srcSlice, sint32 srcMip, LatteTexture* dst, sint32 dstSlice, sint32 dstMip, LatteTexture*& srcSibling, LatteTexture*& dstSibling);
