#include "Cafe/HW/Latte/Renderer/Vulkan/VulkanRenderer.h"
#include "Cafe/HW/Latte/Renderer/Vulkan/LatteTextureVk.h"
#include "Cafe/HW/Latte/Renderer/Vulkan/CachedFBOVk.h"
#include "Cafe/HW/Latte/Core/LatteView.h"

// How near the nearest things in the picture are, for the distance of the screen. The games' scales and
// cameras differ too much for a fixed one: close-ups would come far out of it and wide views be flat behind it.
// A grid of points is read from the scene's depth buffer, which is the one with the most draws in a frame.

// one that has fewer draws isn't a scene
static constexpr uint32 MIN_DRAWS = 4;

VulkanViewDepth::Scene* VulkanRenderer::viewDepth_findScene(const LatteTexture* texture, sint32 slice, sint32 mip)
{
	auto it = std::find_if(m_viewDepth.scenes.begin(), m_viewDepth.scenes.end(), [&](const auto& scene) {
		return scene.texture == texture && scene.slice == slice && scene.mip == mip;
	});
	return it != m_viewDepth.scenes.end() ? &*it : nullptr;
}

void VulkanRenderer::viewDepth_countDraw()
{
	const auto& control = LatteGPUState.contextNew.DB_DEPTH_CONTROL;
	if (!control.get_Z_ENABLE())
		return;
	using E_ZFUNC = Latte::LATTE_DB_DEPTH_CONTROL::E_ZFUNC;
	const E_ZFUNC func = control.get_Z_FUNC();
	const bool isReversed = func == E_ZFUNC::GREATER || func == E_ZFUNC::GEQUAL;
	const LatteTextureView* view = m_view.guestFBO->depthBuffer.texture;
	VulkanViewDepth::Scene* scene = viewDepth_findScene(view->baseTexture, view->firstSlice, view->firstMip);
	if (!scene)
		scene = &m_viewDepth.scenes.emplace_back(VulkanViewDepth::Scene{ view->baseTexture, view->firstSlice, view->firstMip });
	scene->allDraws++;
	if (!control.get_Z_WRITE_ENABLE() || (!isReversed && func != E_ZFUNC::LESS && func != E_ZFUNC::LEQUAL))
		return;
	scene->draws++;
	scene->reversedDraws += isReversed ? 1 : 0;
	const VkViewport& viewport = m_state.currentViewport;
	if (viewport.width * std::abs(viewport.height) <= scene->width * scene->height)
		return;
	scene->x = viewport.x;
	scene->y = std::min(viewport.y, viewport.y + viewport.height);
	scene->width = viewport.width;
	scene->height = std::abs(viewport.height);
	scene->minDepth = viewport.minDepth;
	scene->maxDepth = viewport.maxDepth;
}

void VulkanRenderer::viewDepth_read(const VulkanViewDepth::Scene& scene)
{
	m_viewDepth.readDraws = scene.draws;
	auto* texture = (LatteTextureVk*)scene.texture;
	VkImageSubresourceLayers layers{};
	layers.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
	layers.baseArrayLayer = scene.slice;
	layers.layerCount = 1;
	layers.mipLevel = scene.mip;
	if ((texture->GetImageAspect() & VK_IMAGE_ASPECT_DEPTH_BIT) == 0)
		return;
	if (!m_viewDepth.buffer)
	{
		void* mapped{};
		if (!memoryManager->CreateBuffer(sizeof(uint32) * VulkanViewDepth::POINTS * std::size(m_viewDepth.reads), VK_BUFFER_USAGE_TRANSFER_DST_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, m_viewDepth.buffer, m_viewDepth.memory))
			return;
		vkMapMemory(m_logicalDevice, m_viewDepth.memory, 0, VK_WHOLE_SIZE, 0, &mapped);
		m_viewDepth.values = (const uint32*)mapped;
	}
	// a second one in the same frame takes the place of the first
	VulkanViewDepth::Read& read = m_viewDepth.reads[m_viewDepth.nextRead];
	if (read.isPending && !read.isOfThisFrame)
		return; // the GPU is far behind
	read.isPending = true;
	read.isOfThisFrame = true;
	read.commandBufferId = GetCurrentCommandBufferId();
	read.format = texture->GetFormat();
	read.isReversed = scene.reversedDraws * 2 > scene.draws;
	read.minDepth = scene.minDepth;
	read.maxDepth = scene.maxDepth;

	sint32 width, height;
	texture->GetEffectiveSize(width, height, scene.mip);
	std::array<VkBufferImageCopy, VulkanViewDepth::POINTS> regions{};
	const VkDeviceSize offset = sizeof(uint32) * VulkanViewDepth::POINTS * m_viewDepth.nextRead;
	for (sint32 i = 0; i < VulkanViewDepth::POINTS; i++)
	{
		const sint32 column = i % VulkanViewDepth::COLUMNS, row = i / VulkanViewDepth::COLUMNS;
		regions[i].bufferOffset = offset + sizeof(uint32) * i;
		regions[i].imageSubresource = layers;
		regions[i].imageOffset = { (2 * column + 1) * width / (2 * VulkanViewDepth::COLUMNS), (2 * row + 1) * height / (2 * VulkanViewDepth::ROWS), 0 };
		regions[i].imageExtent = { 1, 1, 1 };
	}
	draw_endRenderPass();
	texture->GetImageObj()->flagForCurrentCommandBuffer();
	VkImageSubresourceLayers allAspects = layers;
	allAspects.aspectMask = texture->GetImageAspect();
	barrier_image<ANY_TRANSFER | IMAGE_WRITE, TRANSFER_READ>(texture, allAspects, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
	vkCmdCopyImageToBuffer(m_state.currentCommandBuffer, texture->GetImageObj()->m_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, m_viewDepth.buffer, (uint32)regions.size(), regions.data());
	barrier_image<TRANSFER_READ, ANY_TRANSFER | IMAGE_READ | IMAGE_WRITE>(texture, allAspects, texture->GetDefaultLayout());
	barrier_bufferRange<TRANSFER_WRITE, HOST_READ>(m_viewDepth.buffer, offset, sizeof(uint32) * VulkanViewDepth::POINTS);
}

// before the content goes
void VulkanRenderer::viewDepth_onClear(LatteTexture* texture, sint32 slice, sint32 mip)
{
	for (auto& scene : m_viewDepth.scenes)
	{
		if (scene.texture != texture || scene.slice != slice || scene.mip != mip)
			continue;
		if (scene.draws >= MIN_DRAWS && scene.draws > m_viewDepth.readDraws)
			viewDepth_read(scene);
		if (LatteView_GetScreen().mode == LatteViewMode::Depth && scene.draws >= MIN_DRAWS && scene.draws >= scene.copyDraws)
		{
			if (LatteTexture* sibling = LatteView_GetOrCreateSibling(texture))
			{
				sint32 width, height;
				texture->GetEffectiveSize(width, height, mip);
				texture_copyImageSubData(texture, mip, 0, 0, slice, sibling, mip, 0, 0, LatteView_GetSiblingSlice(texture, slice), width, height, 1);
				scene.copyDraws = scene.draws;
				scene.copyIsReversed = scene.reversedDraws * 2 > scene.draws;
			}
		}
		scene.draws = scene.reversedDraws = 0;
	}
}

void VulkanRenderer::viewDepth_onTextureDeleted(LatteTexture* texture)
{
	std::erase_if(m_viewDepth.scenes, [texture](const auto& scene) { return scene.texture == texture; });
}

// between two frames
void VulkanRenderer::viewDepth_beginFrame()
{
	const VulkanViewDepth::Scene* best = nullptr;
	for (auto& scene : m_viewDepth.scenes)
	{
		if (scene.draws >= MIN_DRAWS && scene.draws > m_viewDepth.readDraws && (!best || scene.draws > best->draws))
			best = &scene;
	}
	if (best)
		viewDepth_read(*best);
	std::erase_if(m_viewDepth.scenes, [](const auto& scene) { return scene.allDraws == 0; });
	for (auto& scene : m_viewDepth.scenes)
		scene = VulkanViewDepth::Scene{ scene.texture, scene.slice, scene.mip, 0, 0, 0, scene.allDraws };
	if (m_viewDepth.readDraws == 0)
		viewDepth_add(std::nullopt);
	m_viewDepth.readDraws = 0;
	VulkanViewDepth::Read& last = m_viewDepth.reads[m_viewDepth.nextRead];
	if (std::exchange(last.isOfThisFrame, false))
		m_viewDepth.nextRead = (m_viewDepth.nextRead + 1) % std::size(m_viewDepth.reads);

	// the oldest first
	for (size_t i = 0; i < std::size(m_viewDepth.reads); i++)
	{
		const size_t index = (m_viewDepth.nextRead + i) % std::size(m_viewDepth.reads);
		VulkanViewDepth::Read& read = m_viewDepth.reads[index];
		if (!read.isPending)
			continue;
		if (!HasCommandBufferFinished(read.commandBufferId))
			break;
		read.isPending = false;
		viewDepth_evaluate(read, m_viewDepth.values + VulkanViewDepth::POINTS * index);
	}
}

void VulkanRenderer::viewDepth_evaluate(const VulkanViewDepth::Read& read, const uint32* values)
{
	// near plane distance / distance: 1 at the near plane, 0 far away
	std::array<float, VulkanViewDepth::POINTS> points, all{};
	size_t count = 0;
	const float range = read.maxDepth - read.minDepth;
	for (sint32 i = 0; i < VulkanViewDepth::POINTS; i++)
	{
		float depth;
		if (read.format == VK_FORMAT_D16_UNORM)
			depth = (values[i] & 0xFFFF) / 65535.0f;
		else if (read.format == VK_FORMAT_D24_UNORM_S8_UINT)
			depth = (values[i] & 0xFFFFFF) / 16777215.0f;
		else
			depth = std::bit_cast<float>(values[i]);
		if (range != 0.0f)
			depth = (depth - read.minDepth) / range;
		const float nearness = read.isReversed ? depth : 1.0f - depth;
		// not what was cleared, nor a flat picture that's drawn right in front of the camera
		if (nearness > 0.0f && nearness < 0.999f)
			points[count++] = all[i] = nearness;
	}
	m_viewDepth.isReversed = read.isReversed;
	if (count < VulkanViewDepth::POINTS / 16)
		return viewDepth_add(std::nullopt);
	const auto end = points.begin() + count;
	const auto [least, most] = std::minmax_element(points.begin(), end);
	if (*most - *least < *most * 0.01f)
		return viewDepth_add(std::nullopt); // a flat picture
	// Something small far in front of the rest, such as the player's vehicle, mustn't stand far apart in the two eyes
	const auto nearest = points.begin() + std::min(points.size() / 20, count / 5);
	std::nth_element(points.begin(), nearest, end, std::greater<float>());
	const auto small = points.begin() + std::min(points.size() / 100, count / 5);
	std::nth_element(points.begin(), small, nearest + 1, std::greater<float>());
	float distance = std::min(1.0f / *nearest, 2.0f / *small);
	// The usual distance of the screen is 2. No more than half of the picture is in front of it, also where all of
	// it is about as far away
	const auto middle = all.begin() + all.size() / 2;
	std::nth_element(all.begin(), middle, all.end());
	if (*middle > 0.0f)
		distance = std::min(distance, 0.5f / *middle);
	// No camera is this near to things: they have no perspective, and stay at the screen. The backgrounds, which can
	// have one, go behind it
	if (LatteView_GetScreen().mode == LatteViewMode::Geometry)
		distance = std::lerp(std::min(distance, VulkanViewDepth::NO_PERSPECTIVE), distance, std::clamp(1.0f / *nearest - 2.0f, 0.0f, 1.0f));
	viewDepth_add(distance);
}

// slowly in a scene, at once with a new one (as for N64 games, boto/video.cpp)
void VulkanRenderer::viewDepth_add(std::optional<float> distance)
{
	if (!distance)
	{
		if (m_viewDepth.hasScene() && ++m_viewDepth.emptyFrames == VulkanViewDepth::MAX_EMPTY_FRAMES)
			m_viewDepth.nearest = VulkanViewDepth::USUAL_NEAREST;
		return;
	}
	const bool isFirst = !m_viewDepth.hasScene();
	m_viewDepth.emptyFrames = 0;
	const float change = std::log(*distance / m_viewDepth.nearest);
	m_viewDepth.nearest = !isFirst && std::abs(change) < 1.0f ? m_viewDepth.nearest * std::exp(change * 0.1f) : *distance;
	if (static const bool show = std::getenv("BOTO_WIIU_DEPTH") != nullptr; show)
		cemuLog_log(LogType::Force, "LatteView: nearest {:.2f}, now {:.2f}{}, {} warps", *distance, m_viewDepth.nearest, m_viewDepth.isReversed ? ", reversed" : "", m_viewWarp.draws);
}
