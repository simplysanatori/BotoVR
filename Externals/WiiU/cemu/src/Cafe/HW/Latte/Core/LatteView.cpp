#include "Cafe/HW/Latte/Core/LatteView.h"
#include "Cafe/HW/Latte/Core/Latte.h"
#include "Cafe/HW/Latte/Core/LatteTexture.h"
#include "Cafe/HW/Latte/Renderer/Renderer.h"

#ifdef ENABLE_VULKAN
#include "Cafe/HW/Latte/Renderer/Vulkan/VulkanRenderer.h"
#endif

static bool s_requested = false;
static uint32 s_renderTargetCreationDepth = 0;
static uint32 s_siblingEpoch = 1;
static uint32 s_frame = 1;

static FSpinlock s_nextScreenLock;
static LatteViewScreen s_nextScreen;
static LatteViewScreen s_screen; // of the current frame

void LatteView_SetScreen(const LatteViewScreen& screen)
{
	std::unique_lock _l(s_nextScreenLock);
	s_nextScreen = screen;
}

void LatteView_BeginFrame()
{
	LatteViewScreen screen;
	{
		std::unique_lock _l(s_nextScreenLock);
		screen = s_nextScreen;
	}
	if (!s_requested)
		screen = {};
#ifdef ENABLE_VULKAN
	const bool isStereo = screen.mode != LatteViewMode::Off;
	if (isStereo != LatteView_IsStereo())
		VulkanRenderer::GetInstance()->view_setStereo(isStereo);
#endif
	s_screen = screen;
#ifdef ENABLE_VULKAN
	if (isStereo)
	{
		VulkanRenderer::GetInstance()->viewDepth_beginFrame();
		VulkanRenderer::GetInstance()->viewWarp_beginFrame();
	}
#endif
	s_frame++;
#ifdef ENABLE_VULKAN
	VulkanRenderer::GetInstance()->foveation_beginFrame();
#endif
	if (screen.mode == LatteViewMode::Depth)
		s_siblingEpoch++;
}

const LatteViewScreen& LatteView_GetScreen()
{
	return s_screen;
}

bool LatteView_IsStereo()
{
	return s_screen.mode != LatteViewMode::Off;
}

static bool LatteView_IsSiblingOld(const LatteTexture* texture)
{
	return s_screen.mode == LatteViewMode::Depth && texture->viewSiblingFrame != s_frame;
}

bool LatteView_IsSceneSize(sint32 width, sint32 height)
{
	// the GamePad's 854x480: its picture is flat in the headset, and its camera is another one
	if (width >= 848 && width <= 864 && height >= 480 && height <= 488)
		return false;
	// 16:9, also where the height is padded to a multiple of 32
	return width * 10 >= height * 16 && width * 10 <= height * 19;
}

LatteTexture* LatteView_GetOrCreateSibling(LatteTexture* texture)
{
	if (texture->isViewSibling)
		return nullptr;
	if (texture->viewSibling)
		return texture->viewSibling;
	if (texture->hasViewLayer)
	{
		texture->viewSibling = texture;
		texture->viewSiblingValid.assign(texture->GetSliceMipArraySize(), false);
		s_siblingEpoch++;
		return texture;
	}
	uint32 renderTargetCreationDepth = std::exchange(s_renderTargetCreationDepth, 0);
	LatteTexture* sibling = g_renderer->texture_createTextureEx(texture->dim, texture->physAddress, texture->physMipAddress, texture->format, texture->width, texture->height, texture->depth, texture->pitch, texture->mipLevels, texture->swizzle, texture->tileMode, texture->isDepth);
	sibling->isViewSibling = true;
	// texture rules could have changed since, and a size mismatch would overrun copies
	sint32 width, height, siblingWidth, siblingHeight;
	texture->GetEffectiveSize(width, height, 0);
	sibling->GetEffectiveSize(siblingWidth, siblingHeight, 0);
	if (width != siblingWidth || height != siblingHeight)
	{
		cemuLog_logOnce(LogType::Force, "LatteView: Texture {:08x} no longer matches its texture rules, the right view shares it", texture->physAddress);
		delete sibling;
		return nullptr;
	}
	s_renderTargetCreationDepth = renderTargetCreationDepth;
	LatteTexture_InitSliceAndMipInfo(sibling);
	sibling->AllocateOnHost();
	sibling->isDataDefined = true;
	sibling->baseView = sibling->GetOrCreateView(0, sibling->mipLevels, 0, sibling->depth);
	texture->viewSibling = sibling;
	texture->viewSiblingValid.assign(texture->GetSliceMipArraySize(), false);
	s_siblingEpoch++;
	return sibling;
}

void LatteView_DeleteSibling(LatteTexture* texture)
{
	LatteTexture* sibling = texture->viewSibling;
	if (!sibling)
		return;
	if (sibling == texture)
	{
		texture->viewSibling = nullptr;
		texture->viewSiblingValid.clear();
		s_siblingEpoch++;
		return;
	}
#ifdef ENABLE_VULKAN
	if (g_renderer && g_renderer->GetType() == RendererAPI::Vulkan)
		VulkanRenderer::GetInstance()->view_notifySiblingDeleted(texture);
#endif
	texture->viewSibling = nullptr;
	texture->viewSiblingValid.clear();
	while (!sibling->views.empty())
		delete sibling->views[0];
	delete[] sibling->sliceMipInfo;
	sibling->sliceMipInfo = nullptr;
	delete sibling;
	s_siblingEpoch++;
}

sint32 LatteView_GetSiblingSlice(LatteTexture* texture, sint32 sliceIndex)
{
	return texture->viewSibling == texture ? sliceIndex + texture->depth : sliceIndex;
}

bool LatteView_SupportsViewLayer(Latte::E_DIM dim, uint32 depth)
{
	if (dim != Latte::E_DIM::DIM_2D && dim != Latte::E_DIM::DIM_2D_ARRAY)
		return false;
#ifdef ENABLE_VULKAN
	if (!LatteView_UsesMultiview(false) || depth >= VulkanRenderer::GetInstance()->GetMaxMultiviewViewCount())
		return false;
	return true;
#else
	return false;
#endif
}

void LatteView_BeginRenderTargetCreation()
{
	s_renderTargetCreationDepth++;
}

void LatteView_EndRenderTargetCreation()
{
	s_renderTargetCreationDepth--;
}

bool LatteView_CreatesViewLayer(Latte::E_DIM dim, uint32 depth)
{
	return s_renderTargetCreationDepth != 0 && LatteView_SupportsViewLayer(dim, depth);
}

bool LatteView_LacksViewLayer(LatteTexture* texture)
{
	return !texture->hasViewLayer && !texture->viewLayerUnavailable && !texture->isViewSibling && LatteView_SupportsViewLayer(texture->dim, texture->depth);
}

bool LatteView_IsSiblingValid(LatteTexture* texture, sint32 sliceIndex, sint32 mipIndex)
{
	return !LatteView_IsSiblingOld(texture) && LatteView_HasRightPicture(texture, sliceIndex, mipIndex);
}

bool LatteView_HasRightPicture(LatteTexture* texture, sint32 sliceIndex, sint32 mipIndex)
{
	if (!texture->viewSibling || sliceIndex >= texture->depth || mipIndex >= texture->mipLevels)
		return false;
	return texture->viewSiblingValid[texture->GetSliceMipArrayIndex(sliceIndex, mipIndex)];
}

void LatteView_DropOldSibling(LatteTexture* texture)
{
	if (!texture->viewSibling || !LatteView_IsSiblingOld(texture))
		return;
	texture->viewSiblingValid.assign(texture->viewSiblingValid.size(), false);
	texture->viewSiblingFrame = s_frame;
}

void LatteView_SetSiblingValid(LatteTexture* texture, sint32 sliceIndex, sint32 mipIndex, bool isValid)
{
	if (!texture->viewSibling || sliceIndex >= texture->depth || mipIndex >= texture->mipLevels)
		return;
	LatteView_DropOldSibling(texture);
	texture->viewSiblingFrame = s_frame;
	sint32 index = texture->GetSliceMipArrayIndex(sliceIndex, mipIndex);
	if (texture->viewSiblingValid[index] == isValid)
		return;
	texture->viewSiblingValid[index] = isValid;
	s_siblingEpoch++;
}

bool LatteView_HasValidSiblingInRange(LatteTexture* texture, sint32 firstSlice, sint32 numSlice, sint32 firstMip, sint32 numMip)
{
	if (!texture->viewSibling || LatteView_IsSiblingOld(texture))
		return false;
	for (sint32 mip = firstMip; mip < std::min(firstMip + numMip, texture->mipLevels); mip++)
	{
		for (sint32 slice = firstSlice; slice < std::min(firstSlice + numSlice, texture->depth); slice++)
		{
			if (texture->viewSiblingValid[texture->GetSliceMipArrayIndex(slice, mip)])
				return true;
		}
	}
	return false;
}

uint32 LatteView_GetSiblingEpoch()
{
	return s_siblingEpoch;
}

// the sibling is empty until it's seeded, so partial writes need the texture's data first
void LatteView_SeedSibling(LatteTexture* texture, sint32 sliceIndex, sint32 mipIndex)
{
	sint32 width, height;
	texture->GetEffectiveSize(width, height, mipIndex);
	g_renderer->texture_copyImageSubData(texture, mipIndex, 0, 0, sliceIndex, texture->viewSibling, mipIndex, 0, 0, LatteView_GetSiblingSlice(texture, sliceIndex), width, height, 1);
	LatteView_SetSiblingValid(texture, sliceIndex, mipIndex, true);
}

LatteTexture* LatteView_OnTextureClear(LatteTexture* texture, sint32 sliceIndex, sint32 mipIndex)
{
	if (texture->isViewSibling || sliceIndex >= texture->depth)
		return nullptr;
	// a clear is the same for both views. Clearing the sibling is cheaper than copying to it later
	const bool clearSibling = s_screen.mode == LatteViewMode::Geometry && texture->viewSibling;
#ifdef ENABLE_VULKAN
	if (LatteView_IsStereo())
		VulkanRenderer::GetInstance()->viewWarp_onClear(texture, sliceIndex, mipIndex);
#endif
	LatteView_SetSiblingValid(texture, sliceIndex, mipIndex, clearSibling);
	return clearSibling ? texture->viewSibling : nullptr;
}

bool LatteView_OnTextureCopy(LatteTexture* src, sint32 srcSlice, sint32 srcMip, LatteTexture* dst, sint32 dstSlice, sint32 dstMip, LatteTexture*& srcSibling, LatteTexture*& dstSibling)
{
	if (src->isViewSibling || dst->isViewSibling || srcSlice >= src->depth || dstSlice >= dst->depth)
		return false;
#ifdef ENABLE_VULKAN
	if (LatteView_IsStereo())
		VulkanRenderer::GetInstance()->viewWarp_onCopy(src, srcSlice, srcMip, dst, dstSlice, dstMip);
#endif
	if (!LatteView_IsStereo() || !LatteView_IsSiblingValid(src, srcSlice, srcMip))
	{
		LatteView_SetSiblingValid(dst, dstSlice, dstMip, false);
		return false;
	}
	dstSibling = LatteView_GetOrCreateSibling(dst);
	if (!dstSibling)
		return false;
	if (!LatteView_IsSiblingValid(dst, dstSlice, dstMip))
		LatteView_SeedSibling(dst, dstSlice, dstMip);
	srcSibling = src->viewSibling;
	return true;
}

void LatteView_SetRequested(bool requested)
{
	s_requested = requested;
	s_screen = {}; // of the game before
}

bool LatteView_IsRequested()
{
	return s_requested;
}

bool LatteView_UsesMultiview(bool withGeometryShader)
{
#ifdef ENABLE_VULKAN
	if (!s_requested || !g_renderer || g_renderer->GetType() != RendererAPI::Vulkan)
		return false;
	return VulkanRenderer::GetInstance()->SupportsMultiview(withGeometryShader);
#else
	return false;
#endif
}
