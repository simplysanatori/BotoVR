#include "Cafe/HW/Latte/Renderer/Vulkan/VulkanRenderer.h"
#include "Cafe/HW/Latte/Renderer/Vulkan/LatteTextureViewVk.h"
#include "Cafe/HW/Latte/Core/LatteCachedFBO.h"
#include "Cafe/HW/Latte/Core/LatteView.h"

// Foveation: a shading rate image for each size of the TV's passes. The picture is on a screen, where both eyes
// look at the same point, so the image has one layer for both views.

static FSpinlock s_foveationLock;
static VulkanFoveation s_foveation;
static uint32 s_foveationEpoch = 1;
static VkExtent2D s_foveationTexel{};

void VulkanRenderer::foveation_request(VkExtent2D texel)
{
	s_foveationTexel = texel;
	foveation_set({});
}

void VulkanRenderer::foveation_set(const VulkanFoveation& foveation)
{
	std::unique_lock _l(s_foveationLock);
	if (s_foveation == foveation)
		return;
	s_foveation = foveation;
	s_foveationEpoch++;
}

VkExtent2D VulkanRenderer::foveation_getRequested()
{
	return s_foveationTexel;
}

// The GamePad's pictures are 854 wide, and the eyes don't look at them where they look at the TV's
bool VulkanRenderer::foveation_appliesTo(const LatteCachedFBO& fbo) const
{
	if (m_foveation.texel.width == 0)
		return false;
	auto isPicture = [](const LatteTextureView* view) {
		const LatteTexture* texture = view->baseTexture;
		return view->firstMip == 0 && texture->width >= 1000 && LatteView_IsSceneSize(texture->width, texture->height);
	};
	for (auto& colorBuffer : fbo.colorBuffer)
	{
		if (colorBuffer.texture)
			return isPicture(colorBuffer.texture);
	}
	return fbo.depthBuffer.texture && isPicture(fbo.depthBuffer.texture);
}

VKRObjectTextureView* VulkanRenderer::foveation_getRateView(Vector2i size)
{
	const VkExtent2D texel = m_foveation.texel;
	const VkExtent2D extent = { ((uint32)size.x + texel.width - 1) / texel.width, ((uint32)size.y + texel.height - 1) / texel.height };
	for (auto& image : m_foveation.images)
	{
		if (image.size.x == size.x && image.size.y == size.y)
			return image.view;
	}

	VkImageCreateInfo imageInfo{};
	imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	imageInfo.imageType = VK_IMAGE_TYPE_2D;
	imageInfo.format = VK_FORMAT_R8_UINT;
	imageInfo.extent = { extent.width, extent.height, 1 };
	imageInfo.mipLevels = 1;
	imageInfo.arrayLayers = 1;
	imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
	imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
	imageInfo.usage = VK_IMAGE_USAGE_FRAGMENT_SHADING_RATE_ATTACHMENT_BIT_KHR | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	auto* object = new VKRObjectTexture();
	object->m_format = imageInfo.format;
	object->m_flags = 0;
	object->m_imageAspect = VK_IMAGE_ASPECT_COLOR_BIT;
	if (vkCreateImage(m_logicalDevice, &imageInfo, nullptr, &object->m_image) != VK_SUCCESS)
		UnrecoverableError("Failed to create a shading rate image");
	object->m_allocation = memoryManager->imageMemoryAllocate(object->m_image);

	VkImageViewCreateInfo viewInfo{};
	viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
	viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
	viewInfo.image = object->m_image;
	viewInfo.format = imageInfo.format;
	viewInfo.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
	VkImageView view;
	if (vkCreateImageView(m_logicalDevice, &viewInfo, nullptr, &view) != VK_SUCCESS)
		UnrecoverableError("Failed to create the view of a shading rate image");
	auto& image = m_foveation.images.emplace_back();
	image.size = size;
	image.extent = extent;
	image.object = object;
	image.view = new VKRObjectTextureView(object, view);
	return image.view;
}

// Outside of a render pass
void VulkanRenderer::foveation_update(const LatteCachedFBO& fbo)
{
	auto it = std::find_if(m_foveation.images.begin(), m_foveation.images.end(), [&](const auto& image) { return image.size.x == fbo.m_size.x && image.size.y == fbo.m_size.y; });
	if (it == m_foveation.images.end())
		return;
	auto& image = *it;
	VulkanFoveation foveation;
	uint32 epoch;
	{
		std::unique_lock _l(s_foveationLock);
		foveation = s_foveation;
		epoch = s_foveationEpoch;
	}
	// one point for a frame
	if (image.epoch == epoch || (image.epoch != 0 && image.frame == m_foveation.frame))
		return;
	image.frame = m_foveation.frame;

	// log2(width) << 2 | log2(height) of what's shaded at once
	const float texelU = (float)m_foveation.texel.width / (float)image.size.x, texelV = (float)m_foveation.texel.height / (float)image.size.y;
	// on the middle of a texel: the image only changes with the texel that's looked at
	const float centreU = (std::floor(foveation.centre[0] / texelU) + 0.5f) * texelU, centreV = (std::floor(foveation.centre[1] / texelV) + 0.5f) * texelV;
	std::vector<uint8>& rates = m_foveation.rates;
	rates.assign((size_t)image.extent.width * image.extent.height, 0);
	if (foveation.isOn)
	{
		size_t i = 0;
		for (uint32 y = 0; y < image.extent.height; y++)
		{
			const float dy = (((float)y + 0.5f) * texelV - centreV) * 2.0f * (float)image.size.y / (float)image.size.x;
			for (uint32 x = 0; x < image.extent.width; x++)
			{
				const float dx = (((float)x + 0.5f) * texelU - centreU) * 2.0f;
				const float distance = std::sqrt(dx * dx + dy * dy);
				rates[i++] = distance <= foveation.inner ? 0 : distance <= foveation.middle ? foveation.middleRate : foveation.outerRate;
			}
		}
	}
	if (image.epoch != 0 && image.rates == rates)
	{
		image.epoch = epoch;
		return;
	}

	VKRSynchronizedRingAllocator& stagingAllocator = memoryManager->getStagingAllocator();
	auto reservation = stagingAllocator.AllocateBufferMemory((uint32)rates.size(), 4);
	memcpy(reservation.memPtr, rates.data(), rates.size());
	stagingAllocator.FlushReservation(reservation);

	VkImageMemoryBarrier barrier{};
	barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
	barrier.oldLayout = image.epoch != 0 ? VK_IMAGE_LAYOUT_FRAGMENT_SHADING_RATE_ATTACHMENT_OPTIMAL_KHR : VK_IMAGE_LAYOUT_UNDEFINED;
	barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	barrier.srcAccessMask = image.epoch != 0 ? VK_ACCESS_FRAGMENT_SHADING_RATE_ATTACHMENT_READ_BIT_KHR : 0;
	barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.image = image.object->m_image;
	barrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
	vkCmdPipelineBarrier(m_state.currentCommandBuffer, VK_PIPELINE_STAGE_FRAGMENT_SHADING_RATE_ATTACHMENT_BIT_KHR, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);

	VkBufferImageCopy region{};
	region.bufferOffset = reservation.bufferOffset;
	region.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
	region.imageExtent = { image.extent.width, image.extent.height, 1 };
	vkCmdCopyBufferToImage(m_state.currentCommandBuffer, reservation.vkBuffer, image.object->m_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

	barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	barrier.newLayout = VK_IMAGE_LAYOUT_FRAGMENT_SHADING_RATE_ATTACHMENT_OPTIMAL_KHR;
	barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	barrier.dstAccessMask = VK_ACCESS_FRAGMENT_SHADING_RATE_ATTACHMENT_READ_BIT_KHR;
	vkCmdPipelineBarrier(m_state.currentCommandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADING_RATE_ATTACHMENT_BIT_KHR, 0, 0, nullptr, 0, nullptr, 1, &barrier);

	image.object->flagForCurrentCommandBuffer();
	image.epoch = epoch;
	image.rates = rates;
}

void VulkanRenderer::foveation_cleanup()
{
	for (auto& image : m_foveation.images)
	{
		ReleaseDestructibleObject(image.view);
		ReleaseDestructibleObject(image.object);
	}
	m_foveation.images.clear();
}
