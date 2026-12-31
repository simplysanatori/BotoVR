#include "Cafe/HW/Latte/Renderer/Vulkan/VulkanRenderer.h"
#include "Cafe/HW/Latte/Renderer/Vulkan/LatteTextureVk.h"
#include "Cafe/HW/Latte/Renderer/Vulkan/LatteTextureViewVk.h"
#include "Cafe/HW/Latte/Renderer/Vulkan/CachedFBOVk.h"
#include "Cafe/HW/Latte/Renderer/Vulkan/RendererShaderVk.h"
#include "Cafe/HW/Latte/Core/LatteShader.h"
#include "Cafe/HW/Latte/Core/LatteView.h"

// LatteViewMode::Depth: the scene is drawn once, and the right view's picture is made from it and the depth
// buffer. That happens before the first draw of the HUD, which then goes to both views, or else at scan-out.
// The search in the shader is the one of Azahar VR (vk_depth_shift.cpp).


static const char* s_viewWarpVS = R"(#version 450
void main()
{
	gl_Position = vec4(float((gl_VertexIndex & 1) << 2) - 1.0, float((gl_VertexIndex & 2) << 1) - 1.0, 0.0, 1.0);
}
)";

static const char* s_viewWarpPS = R"(#version 450
layout(location = 0) out vec4 passPixelColor;
layout(binding = 0) uniform sampler2D textureColor;
layout(binding = 1) uniform sampler2D textureDepth;
layout(push_constant) uniform pushConstants
{
	vec4 size; // of the picture in the color texture and of its depth
	vec4 depthOffsetRange; // offset in the texture, depth of the near plane, 1 / (far plane - near plane)
	float shift; // of what's far away, in pixels
	float screen; // nearness of the screen
	float isReversed;
	float limit; // in front of the screen, in shifts
}uf;

float nearness(vec2 p)
{
	ivec2 t = ivec2(p * uf.size.zw / uf.size.xy + uf.depthOffsetRange.xy);
	float depth = (texelFetch(textureDepth, t, 0).r - uf.depthOffsetRange.z) * uf.depthOffsetRange.w;
	return uf.isReversed > 0.5 ? depth : 1.0 - depth;
}

float shiftOf(vec2 p)
{
	float n = nearness(p);
	if (n >= 0.999)
		return 0.0; // a flat picture right in front of the camera
	return clamp(1.0 - n / uf.screen, -uf.limit, 1.0);
}

vec2 at(vec2 p, float t)
{
	return vec2(clamp(p.x - uf.shift * t, 0.5, uf.size.x - 0.5), p.y);
}

void main()
{
	vec2 o = gl_FragCoord.xy;
	vec2 textureSizeColor = vec2(textureSize(textureColor, 0));
	if (o.x >= uf.size.x || o.y >= uf.size.y)
	{
		passPixelColor = texelFetch(textureColor, ivec2(o), 0);
		return;
	}
	// from the front to the back, the first point that lands here
	const float JUMP = 0.08;
	float first = -uf.limit;
	int steps = clamp(int(ceil(abs(uf.shift) * (1.0 - first) * 0.5)), 12, 40);
	float stepSize = (1.0 - first) / float(steps);
	float prevT = first;
	float prevShift = shiftOf(at(o, prevT));
	vec2 p = o;
	bool found = false;
	float farthest = -2.0;
	for (int i = 1; i <= steps; i++)
	{
		float t = first + stepSize * float(i);
		float s = shiftOf(at(o, t));
		if (s > farthest)
		{
			farthest = s;
			p = at(o, t);
		}
		if (prevShift - prevT >= 0.0 && s - t <= 0.0)
		{
			float loT = prevT, hiT = t, loS = prevShift, hiS = s;
			for (int r = 0; r < 3; r++)
			{
				float midT = 0.5 * (loT + hiT);
				float midS = shiftOf(at(o, midT));
				if (midS >= midT)
				{
					loT = midT;
					loS = midS;
				}
				else
				{
					hiT = midT;
					hiS = midS;
				}
			}
			if (abs(hiS - loS) > JUMP)
			{
				// nothing lands here, it's what the near thing hides. The background goes on
				float backS = max(loS, hiS);
				p = at(o, backS);
				if (shiftOf(p) < backS - JUMP)
				{
					float edgeT = loS > hiS ? loT : hiT;
					float direction = loS > hiS ? -1.0 : 1.0;
					p = at(o, edgeT);
					vec2 further = vec2(clamp(p.x - sign(uf.shift) * direction * 2.0, 0.5, uf.size.x - 0.5), p.y);
					if (shiftOf(further) >= backS - JUMP)
						p = further;
				}
			}
			else
			{
				float loE = loS - loT, hiE = hiS - hiT;
				p = at(o, mix(loT, hiT, loE - hiE > 0.00001 ? clamp(loE / (loE - hiE), 0.0, 1.0) : 0.5));
			}
			found = true;
			break;
		}
		prevT = t;
		prevShift = s;
	}
	passPixelColor = textureLod(textureColor, p / textureSizeColor, 0.0);
}
)";

struct ViewWarpPushConstants
{
	float size[4];
	float depthOffsetRange[4];
	float shift;
	float screen;
	float isReversed;
	float limit;
};

// the height can be padded to a multiple of 32
static void ViewWarp_getPictureSize(LatteTexture* texture, sint32 mip, sint32& width, sint32& height)
{
	texture->GetEffectiveSize(width, height, mip);
	const sint32 pictureHeight = (width * 9 + 8) / 16;
	if (height > pictureHeight && (height - pictureHeight) * 720 < 32 * pictureHeight)
		height = pictureHeight;
}

VulkanViewWarp::Carrier* VulkanRenderer::viewWarp_findCarrier(LatteTexture* texture, sint32 slice, sint32 mip)
{
	auto it = std::find_if(m_viewWarp.carriers.begin(), m_viewWarp.carriers.end(), [&](const auto& carrier) {
		return carrier.texture == texture && carrier.slice == slice && carrier.mip == mip;
	});
	return it != m_viewWarp.carriers.end() ? &*it : nullptr;
}

void VulkanRenderer::viewWarp_carry(LatteTexture* texture, sint32 slice, sint32 mip, const VulkanViewWarp::Carrier& from)
{
	if (viewWarp_findCarrier(texture, slice, mip))
		return;
	VulkanViewWarp::Carrier carrier = from;
	carrier.texture = texture;
	carrier.slice = slice;
	carrier.mip = mip;
	m_viewWarp.carriers.emplace_back(carrier);
}

void VulkanRenderer::viewWarp_onCopy(LatteTexture* source, sint32 sourceSlice, sint32 sourceMip, LatteTexture* destination, sint32 slice, sint32 mip)
{
	if (source->isDepth || destination->isDepth)
		return;
	std::erase_if(m_viewWarp.carriers, [&](const auto& carrier) { return carrier.texture == destination && carrier.slice == slice && carrier.mip == mip; });
	if (const auto* carrier = viewWarp_findCarrier(source, sourceSlice, sourceMip))
		viewWarp_carry(destination, slice, mip, VulkanViewWarp::Carrier(*carrier));
}

void VulkanRenderer::viewWarp_onClear(LatteTexture* texture, sint32 slice, sint32 mip)
{
	std::erase_if(m_viewWarp.carriers, [&](const auto& carrier) { return carrier.texture == texture && carrier.slice == slice && carrier.mip == mip; });
}

void VulkanRenderer::viewWarp_onTextureDeleted(LatteTexture* texture)
{
	std::erase_if(m_viewWarp.carriers, [texture](const auto& carrier) { return carrier.texture == texture || carrier.depth == texture; });
}

void VulkanRenderer::viewWarp_beginFrame()
{
	m_viewWarp.carriers.clear();
}

// Follows the scene through the game's passes, up to the first draw of the HUD. Mode Depth makes the right view's
// picture there, and returns true if it did
bool VulkanRenderer::viewWarp_beforeDraw(uint32 vertexCount)
{
	const bool isDepthMode = LatteView_GetScreen().mode == LatteViewMode::Depth;
	CachedFBOVk* fbo = m_view.guestFBO;
	m_viewWarp.isHud = false;
	for (auto& buffer : fbo->colorBuffer)
	{
		if (buffer.texture && isDepthMode)
			LatteView_DropOldSibling(buffer.texture->baseTexture);
	}
	if (!m_view.isSceneFBO)
		return false;
	const auto& depthControl = LatteGPUState.contextNew.DB_DEPTH_CONTROL;
	const LatteTextureView* depth = fbo->depthBuffer.texture;
	const bool usesDepth = depth && depthControl.get_Z_ENABLE() && (depthControl.get_Z_WRITE_ENABLE() || depthControl.get_Z_FUNC() != Latte::LATTE_DB_DEPTH_CONTROL::E_ZFUNC::ALWAYS);
	if (usesDepth)
	{
		for (auto& buffer : fbo->colorBuffer)
		{
			if (const LatteTextureView* view = buffer.texture)
				viewWarp_carry(view->baseTexture, view->firstSlice, view->firstMip, { nullptr, 0, 0, depth->baseTexture, depth->firstSlice, depth->firstMip });
		}
		return false;
	}
	m_viewWarp.isHud = !m_viewDepth.hasScene(); // a menu or a film
	const LatteTextureView* target = fbo->colorBuffer[0].texture;
	auto* carrier = target ? viewWarp_findCarrier(target->baseTexture, target->firstSlice, target->firstMip) : nullptr;
	if (carrier && carrier->isDone)
	{
		m_viewWarp.isHud = true;
		return false;
	}
	LatteDecompilerShader* pixelShader = LatteSHRC_GetActivePixelShader();
	if (!pixelShader)
		return false;
	for (sint32 i = 0; i < pixelShader->resourceMapping.getTextureCount(); i++)
	{
		const LatteTextureViewVk* view = m_state.boundTexture[LATTE_CEMU_PS_TEX_UNIT_BASE + pixelShader->resourceMapping.getRelativeTextureUnitFromRelativeBindingPoint(i)];
		if (!view)
			continue;
		const auto* source = viewWarp_findCarrier(view->baseTexture, view->firstSlice, view->firstMip);
		if (!source)
			continue;
		const VulkanViewWarp::Carrier from = *source;
		for (auto& buffer : fbo->colorBuffer)
		{
			if (const LatteTextureView* target = buffer.texture)
			{
				viewWarp_carry(target->baseTexture, target->firstSlice, target->firstMip, from);
				if (from.isDone)
					viewWarp_findCarrier(target->baseTexture, target->firstSlice, target->firstMip)->isDone = true;
			}
		}
		// A copy of the picture: what's in it has moved already, and the rectangle can have a perspective of its own
		m_viewWarp.isHud |= vertexCount <= 6;
		return false; // an effect
	}
	// Neither the scene nor an effect: the HUD, if the scene has everything that it had in the last frame
	if (!carrier)
		return false;
	const auto* scene = viewDepth_findScene(carrier->depth, carrier->depthSlice, carrier->depthMip);
	if (!scene || scene->allDraws * 5 < scene->lastDraws * 4)
		return false;
	carrier->isDone = true;
	m_viewWarp.isHud = true;
	return isDepthMode && viewWarp_draw(VulkanViewWarp::Carrier(*carrier));
}

// at scan-out
void VulkanRenderer::viewWarp_finish(LatteTextureView* view)
{
	auto* carrier = viewWarp_findCarrier(view->baseTexture, view->firstSlice, view->firstMip);
	if (!carrier || carrier->isDone)
		return;
	carrier->isDone = true;
	viewWarp_draw(VulkanViewWarp::Carrier(*carrier));
}

VulkanViewWarp::Pipeline* VulkanRenderer::viewWarp_getPipeline(LatteTextureVk* target)
{
	auto it = m_viewWarp.pipelines.find(target->GetFormat());
	if (it != m_viewWarp.pipelines.end())
		return &it->second;
	if (!m_viewWarp.vertexShader)
	{
		m_viewWarp.vertexShader = new RendererShaderVk(RendererShader::ShaderType::kVertex, 0, 0, false, false, s_viewWarpVS);
		m_viewWarp.vertexShader->PreponeCompilation(true);
		m_viewWarp.pixelShader = new RendererShaderVk(RendererShader::ShaderType::kFragment, 0, 0, false, false, s_viewWarpPS);
		m_viewWarp.pixelShader->PreponeCompilation(true);
		for (size_t i = 0; i < std::size(m_viewWarp.samplers); i++)
		{
			VkSamplerCreateInfo samplerInfo{};
			samplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
			samplerInfo.magFilter = samplerInfo.minFilter = i == 0 ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
			samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
			samplerInfo.addressModeU = samplerInfo.addressModeV = samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
			vkCreateSampler(m_logicalDevice, &samplerInfo, nullptr, &m_viewWarp.samplers[i]);
		}
	}
	VulkanViewWarp::Pipeline& pipeline = m_viewWarp.pipelines[target->GetFormat()];

	VKRObjectRenderPass::AttachmentInfo_t attachmentInfo{};
	attachmentInfo.colorAttachment[0].viewObj = ((LatteTextureViewVk*)target->baseView)->GetIdentityView();
	attachmentInfo.colorAttachment[0].format = target->GetFormat();
	pipeline.renderPass = new VKRObjectRenderPass(attachmentInfo, 1);

	auto* object = new VKRObjectPipeline();
	object->addRef(pipeline.renderPass);
	VkDescriptorSetLayoutBinding bindings[2]{};
	for (uint32 i = 0; i < std::size(bindings); i++)
	{
		bindings[i].binding = i;
		bindings[i].descriptorCount = 1;
		bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		bindings[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
	}
	VkDescriptorSetLayoutCreateInfo setLayoutInfo{};
	setLayoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
	setLayoutInfo.bindingCount = (uint32)std::size(bindings);
	setLayoutInfo.pBindings = bindings;
	VkPushConstantRange pushConstantRange{ VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(ViewWarpPushConstants) };
	VkPipelineLayoutCreateInfo layoutInfo{};
	layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
	layoutInfo.setLayoutCount = 1;
	layoutInfo.pSetLayouts = &object->m_pixelDSL;
	layoutInfo.pushConstantRangeCount = 1;
	layoutInfo.pPushConstantRanges = &pushConstantRange;
	if (vkCreateDescriptorSetLayout(m_logicalDevice, &setLayoutInfo, nullptr, &object->m_pixelDSL) != VK_SUCCESS || vkCreatePipelineLayout(m_logicalDevice, &layoutInfo, nullptr, &object->m_pipelineLayout) != VK_SUCCESS)
		UnrecoverableError("Failed to create the layout for the right view's picture");

	const VkPipelineShaderStageCreateInfo stages[] = {
		CreatePipelineShaderStageCreateInfo(VK_SHADER_STAGE_VERTEX_BIT, m_viewWarp.vertexShader->GetShaderModule(), "main"),
		CreatePipelineShaderStageCreateInfo(VK_SHADER_STAGE_FRAGMENT_BIT, m_viewWarp.pixelShader->GetShaderModule(), "main"),
	};
	VkPipelineVertexInputStateCreateInfo vertexInput{};
	vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
	VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
	inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
	inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
	VkPipelineViewportStateCreateInfo viewportState{};
	viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
	viewportState.viewportCount = 1;
	viewportState.scissorCount = 1;
	VkPipelineRasterizationStateCreateInfo rasterizer{};
	rasterizer.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
	rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
	rasterizer.cullMode = VK_CULL_MODE_NONE;
	rasterizer.lineWidth = 1.0f;
	VkPipelineMultisampleStateCreateInfo multisampling{};
	multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
	multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
	VkPipelineDepthStencilStateCreateInfo depthStencil{};
	depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
	VkPipelineColorBlendAttachmentState blendAttachment{};
	blendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
	VkPipelineColorBlendStateCreateInfo colorBlending{};
	colorBlending.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
	colorBlending.attachmentCount = 1;
	colorBlending.pAttachments = &blendAttachment;
	const VkDynamicState dynamicStates[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
	VkPipelineDynamicStateCreateInfo dynamicState{};
	dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
	dynamicState.dynamicStateCount = (uint32)std::size(dynamicStates);
	dynamicState.pDynamicStates = dynamicStates;
	VkGraphicsPipelineCreateInfo pipelineInfo{};
	pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
	pipelineInfo.stageCount = (uint32)std::size(stages);
	pipelineInfo.pStages = stages;
	pipelineInfo.pVertexInputState = &vertexInput;
	pipelineInfo.pInputAssemblyState = &inputAssembly;
	pipelineInfo.pViewportState = &viewportState;
	pipelineInfo.pRasterizationState = &rasterizer;
	pipelineInfo.pMultisampleState = &multisampling;
	pipelineInfo.pDepthStencilState = &depthStencil;
	pipelineInfo.pColorBlendState = &colorBlending;
	pipelineInfo.pDynamicState = &dynamicState;
	pipelineInfo.layout = object->m_pipelineLayout;
	pipelineInfo.renderPass = pipeline.renderPass->m_renderPass;
	VkPipeline vkPipeline = VK_NULL_HANDLE;
	if (const VkResult result = vkCreateGraphicsPipelines(m_logicalDevice, m_pipeline_cache, 1, &pipelineInfo, nullptr, &vkPipeline); result != VK_SUCCESS)
		cemuLog_log(LogType::Force, "Failed to create the pipeline for the right view's picture: {}", (sint32)result);
	object->SetPipeline(vkPipeline);
	pipeline.pipeline = object;
	return &pipeline;
}

bool VulkanRenderer::viewWarp_draw(const VulkanViewWarp::Carrier& carrier)
{
	const auto* scene = viewDepth_findScene(carrier.depth, carrier.depthSlice, carrier.depthMip);
	if (!scene)
		return false;
	auto* color = (LatteTextureVk*)carrier.texture;
	auto* sibling = (LatteTextureVk*)LatteView_GetOrCreateSibling(color);
	if (!sibling || color->IsCompressedFormat())
		return false;
	// the game cleared it since
	auto* depth = (LatteTextureVk*)carrier.depth;
	sint32 depthSlice = carrier.depthSlice;
	const bool usesCopy = scene->copyDraws > scene->draws;
	if (usesCopy)
	{
		if (!depth->viewSibling)
			return false;
		depthSlice = LatteView_GetSiblingSlice(depth, depthSlice);
		depth = (LatteTextureVk*)depth->viewSibling;
	}
	else if (scene->draws == 0)
		return false;
	VulkanViewWarp::Pipeline* pipeline = viewWarp_getPipeline(sibling);
	if (!pipeline->pipeline->GetPipeline())
		return false;
	const sint32 siblingSlice = LatteView_GetSiblingSlice(color, carrier.slice);

	draw_endRenderPass();
	sint32 width, height;
	color->GetEffectiveSize(width, height, carrier.mip);
	auto* targetView = ((LatteTextureViewVk*)sibling->GetOrCreateView(Latte::E_DIM::DIM_2D, sibling->format, carrier.mip, 1, siblingSlice, 1))->GetIdentityView();
	std::array<VKRObjectTextureView*, 1> attachments = { targetView };
	auto* framebuffer = new VKRObjectFramebuffer(pipeline->renderPass, attachments, Vector2i(width, height));
	VKRObjectTextureView* views[2] = { surfaceCopy_createImageView(color, carrier.slice, carrier.mip), surfaceCopy_createImageView(depth, depthSlice, carrier.depthMip) };
	auto* descriptorSet = new VKRObjectDescriptorSet();
	if (!AllocateDrawDescriptorSet(pipeline->pipeline->m_pixelDSL, descriptorSet->descriptorSet, descriptorSet->pool))
		UnrecoverableError("Failed to allocate the descriptor set for the right view's picture");
	VkDescriptorImageInfo imageInfos[2]{};
	VkWriteDescriptorSet writes[2]{};
	LatteTextureVk* textures[2] = { color, depth };
	for (uint32 i = 0; i < std::size(writes); i++)
	{
		descriptorSet->addRef(views[i]);
		imageInfos[i].sampler = m_viewWarp.samplers[i == 0 && FormatSupportsLinearFilter(color->GetFormat()) ? 1 : 0];
		imageInfos[i].imageView = views[i]->m_textureImageView;
		imageInfos[i].imageLayout = textures[i]->GetDefaultLayout();
		writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		writes[i].dstSet = descriptorSet->descriptorSet;
		writes[i].dstBinding = i;
		writes[i].descriptorCount = 1;
		writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		writes[i].pImageInfo = &imageInfos[i];
	}
	vkUpdateDescriptorSets(m_logicalDevice, (uint32)std::size(writes), writes, 0, nullptr);

	const LatteViewScreen& screen = LatteView_GetScreen();
	sint32 pictureWidth, pictureHeight, depthWidth, depthHeight;
	ViewWarp_getPictureSize(color, carrier.mip, pictureWidth, pictureHeight);
	depth->GetEffectiveSize(depthWidth, depthHeight, carrier.depthMip);
	ViewWarpPushConstants constants{};
	const float range = scene->maxDepth - scene->minDepth;
	const float depthX = std::clamp(scene->x, 0.0f, (float)depthWidth - 1.0f), depthY = std::clamp(scene->y, 0.0f, (float)depthHeight - 1.0f);
	constants.size[0] = (float)pictureWidth;
	constants.size[1] = (float)pictureHeight;
	constants.size[2] = std::min(scene->width, (float)depthWidth - depthX);
	constants.size[3] = std::min(scene->height, (float)depthHeight - depthY);
	constants.depthOffsetRange[0] = depthX;
	constants.depthOffsetRange[1] = depthY;
	constants.depthOffsetRange[2] = scene->minDepth;
	constants.depthOffsetRange[3] = range != 0.0f ? 1.0f / range : 1.0f;
	constants.shift = (screen.shift[1] - screen.shift[0]) * 0.5f * (float)pictureWidth; // the left one stays as it is
	constants.screen = 1.0f / std::max(screen.distance * m_viewDepth.nearest, 0.001f);
	constants.isReversed = (usesCopy ? scene->copyIsReversed : scene->reversedDraws * 2 > scene->draws) ? 1.0f : 0.0f;
	constants.limit = 1.5f;

	VkImageSubresourceLayers colorLayers{ VK_IMAGE_ASPECT_COLOR_BIT, (uint32)carrier.mip, (uint32)carrier.slice, 1 };
	VkImageSubresourceLayers depthLayers{ depth->GetImageAspect(), (uint32)carrier.depthMip, (uint32)depthSlice, 1 };
	VkImageSubresourceLayers siblingLayers{ VK_IMAGE_ASPECT_COLOR_BIT, (uint32)carrier.mip, (uint32)siblingSlice, 1 };
	barrier_image<IMAGE_WRITE | ANY_TRANSFER, IMAGE_READ>(color, colorLayers, color->GetDefaultLayout());
	barrier_image<IMAGE_WRITE | ANY_TRANSFER, IMAGE_READ>(depth, depthLayers, depth->GetDefaultLayout());
	barrier_image<IMAGE_READ | IMAGE_WRITE | ANY_TRANSFER, IMAGE_WRITE>(sibling, siblingLayers, sibling->GetDefaultLayout());

	for (LatteTextureVk* texture : { color, depth, sibling })
		texture->GetImageObj()->flagForCurrentCommandBuffer();
	framebuffer->flagForCurrentCommandBuffer();
	descriptorSet->flagForCurrentCommandBuffer();
	pipeline->pipeline->flagForCurrentCommandBuffer();

	const VkCommandBuffer commandBuffer = m_state.currentCommandBuffer;
	const VkViewport viewport{ 0.0f, 0.0f, (float)width, (float)height, 0.0f, 1.0f };
	const VkRect2D area{ { 0, 0 }, { (uint32)width, (uint32)height } };
	VkRenderPassBeginInfo renderPassInfo{};
	renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
	renderPassInfo.renderPass = pipeline->renderPass->m_renderPass;
	renderPassInfo.framebuffer = framebuffer->m_frameBuffer;
	renderPassInfo.renderArea = area;
	vkCmdSetViewport(commandBuffer, 0, 1, &viewport);
	vkCmdSetScissor(commandBuffer, 0, 1, &area);
	vkCmdBeginRenderPass(commandBuffer, &renderPassInfo, VK_SUBPASS_CONTENTS_INLINE);
	vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline->pipeline->GetPipeline());
	vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline->pipeline->m_pipelineLayout, 0, 1, &descriptorSet->descriptorSet, 0, nullptr);
	vkCmdPushConstants(commandBuffer, pipeline->pipeline->m_pipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(constants), &constants);
	vkCmdDraw(commandBuffer, 3, 1, 0, 0);
	vkCmdEndRenderPass(commandBuffer);

	barrier_image<IMAGE_READ, IMAGE_READ | IMAGE_WRITE | ANY_TRANSFER>(color, colorLayers, color->GetDefaultLayout());
	barrier_image<IMAGE_READ, IMAGE_READ | IMAGE_WRITE | ANY_TRANSFER>(depth, depthLayers, depth->GetDefaultLayout());
	barrier_image<IMAGE_WRITE, IMAGE_READ | IMAGE_WRITE | ANY_TRANSFER>(sibling, siblingLayers, sibling->GetDefaultLayout());

	ReleaseDestructibleObject(framebuffer);
	ReleaseDestructibleObject(descriptorSet);
	for (VKRObjectTextureView* view : views)
		ReleaseDestructibleObject(view);
	LatteView_SetSiblingValid(color, carrier.slice, carrier.mip, true);
	view_invalidateBindings();
	m_viewWarp.draws++;
	return true;
}

void VulkanRenderer::viewWarp_cleanup()
{
	for (auto& [format, pipeline] : m_viewWarp.pipelines)
	{
		ReleaseDestructibleObject(pipeline.pipeline);
		ReleaseDestructibleObject(pipeline.renderPass);
	}
	m_viewWarp.pipelines.clear();
	delete m_viewWarp.vertexShader;
	delete m_viewWarp.pixelShader;
	m_viewWarp.vertexShader = m_viewWarp.pixelShader = nullptr;
	for (VkSampler& sampler : m_viewWarp.samplers)
		vkDestroySampler(m_logicalDevice, std::exchange(sampler, VK_NULL_HANDLE), nullptr);
}
