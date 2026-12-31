#pragma once

// how finely the TV's picture is drawn around a point of it
struct VulkanFoveation
{
	bool isOn{};
	float centre[2]{ 0.5f, 0.5f }; // from the left and the top
	float inner{ 1.0f }, middle{ 1.0f }; // rings, in halves of the picture's width. Up to the inner one it's in full detail
	uint8 middleRate{}, outerRate{}; // log2(width) << 2 | log2(height)
	bool operator==(const VulkanFoveation&) const = default;
};

struct VulkanFoveationState
{
	struct Image
	{
		Vector2i size;
		VkExtent2D extent;
		class VKRObjectTexture* object;
		class VKRObjectTextureView* view;
		uint32 epoch{}; // 0: nothing in it yet
		uint32 frame{};
		std::vector<uint8> rates;
	};
	VkExtent2D texel{}; // width 0: off
	uint32 frame{};
	std::vector<Image> images;
	std::vector<uint8> rates;
};

class CachedFBOVk;
class LatteTexture;
class LatteQueryObjectVk;
struct VkDescriptorSetInfo;
struct LatteDecompilerShader;

enum class VulkanViewCommandType : uint8
{
	BindPipeline,
	BindIndexBuffer,
	BindVertexBuffer,
	SetViewport,
	SetScissor,
	SetDepthBias,
	SetBlendConstants,
	SetFeedbackLoop,
	Barrier,
	BindDescriptorSet,
	Draw,
	DrawIndexed,
};

struct VulkanViewCommand
{
	VulkanViewCommandType type;
	union
	{
		VkPipeline pipeline;
		struct
		{
			VkBuffer buffer;
			VkDeviceSize offset;
			VkIndexType indexType;
		}indexBuffer;
		struct
		{
			uint32 index;
			VkBuffer buffer;
			VkDeviceSize offset;
		}vertexBuffer;
		VkViewport viewport;
		VkRect2D scissor;
		float depthBias[3]; // constant, clamp, slope
		float blendConstants[4];
		VkImageAspectFlags feedbackLoopAspect;
		struct
		{
			VkPipelineStageFlags srcStage;
			VkPipelineStageFlags dstStage;
			VkAccessFlags srcAccess;
			VkAccessFlags dstAccess;
			VkDependencyFlags dependencyFlags;
		}barrier;
		struct
		{
			VkPipelineLayout layout;
			uint32 setIndex;
			VkDescriptorSet set;
			uint32 dynamicOffsetStart;
			uint32 dynamicOffsetCount;
		}descriptorSet;
		struct
		{
			uint32 count;
			uint32 instanceCount;
			uint32 baseVertex;
			uint32 baseInstance;
		}draw;
	};
};

struct VulkanViewStageBinding
{
	VkDescriptorSet set{};
	uint32 dynamicOffsets[17]{};
	sint32 dynamicOffsetCount{-1};
};

struct VulkanViewUniformData
{
	LatteDecompilerShader* shader{};
	uint32 leftOffset{};
	uint32 rightOffset{};
	uint64 commandBufferId{};
};

struct VulkanViewState
{
	bool isStereo{};
	bool isRecording{};
	bool drawNeedsRight{};
	bool hasNoRightPass{};
	bool restoreBindings{};
	bool hasRightPass{};
	bool hasRightPicture[2]{}; // TV and GamePad, of the picture that is shown
	VkFramebuffer overlayFramebuffer{}; // the right view's, while the overlay is made
	VkExtent2D overlayExtent{};
	VkRenderPass renderPass{};
	VkFramebuffer framebuffer{};
	VkExtent2D extent{};
	CachedFBOVk* rightFBO{};
	VkRenderingInfoKHR renderingInfo{};
	VkRenderingAttachmentInfoKHR colorAttachments[8]{};
	VkRenderingAttachmentInfoKHR depthAttachment{};
	VkRenderingAttachmentInfoKHR stencilAttachment{};
	std::vector<VulkanViewCommand> commands;
	std::vector<uint32> dynamicOffsets;
	std::vector<std::pair<LatteTexture*, uint32>> pendingSeeds; // texture and slice/mip index
	struct
	{
		VkBuffer buffer{};
		VkDeviceSize offset{};
	}vertexBinding[Latte::GPU_LIMITS::NUM_VERTEX_BUFFERS];
	VkBuffer indexBuffer{};
	VkDeviceSize indexBufferOffset{};
	VkIndexType indexType{};
	float depthBias[3]{};
	float blendConstants[4]{};
	struct
	{
		VkPipeline pipeline;
		VkPipelineLayout layout;
		VkBuffer indexBuffer;
		VkDeviceSize indexBufferOffset;
		VkIndexType indexType;
		VkBuffer vertexBuffer[Latte::GPU_LIMITS::NUM_VERTEX_BUFFERS];
		VkDeviceSize vertexOffset[Latte::GPU_LIMITS::NUM_VERTEX_BUFFERS];
		VkViewport viewport;
		VkRect2D scissor;
		float depthBias[3];
		float blendConstants[4];
		VkImageAspectFlags feedbackLoopAspect;
		VulkanViewStageBinding stage[(size_t)LatteConst::ShaderType::TotalCount];
	}bound;
	std::unordered_map<CachedFBOVk*, CachedFBOVk*> rightFBOs;
	struct RightDescriptorSet
	{
		uint32 siblingEpoch;
		VkDescriptorSetInfo* set;
	};
	std::unordered_map<VkDescriptorSetInfo*, RightDescriptorSet> rightDescriptorSets;
	std::unordered_set<VkDescriptorSetInfo*> knownRightDescriptorSets;
	// multiview
	CachedFBOVk* guestFBO{};
	bool isSceneFBO{}; // LatteView_IsSceneSize
	bool isMultiviewFBO{};
	bool buildPairDescriptorSet{};
	std::unordered_map<CachedFBOVk*, CachedFBOVk*> multiviewFBOs;
	std::unordered_map<VkDescriptorSetInfo*, RightDescriptorSet> pairDescriptorSets;
	std::unordered_set<VkDescriptorSetInfo*> knownPairDescriptorSets;
	VulkanViewUniformData uniformData[(size_t)LatteConst::ShaderType::TotalCount];
};

// VulkanRendererViewDepth.cpp
struct VulkanViewDepth
{
	static constexpr sint32 COLUMNS = 16, ROWS = 9, POINTS = COLUMNS * ROWS;
	static constexpr float USUAL_NEAREST = 10.0f;
	static constexpr float NO_PERSPECTIVE = 0.5f; // whatever has one after all goes behind the screen
	struct Scene
	{
		LatteTexture* texture;
		sint32 slice;
		sint32 mip;
		uint32 draws{}; // that write to it, since its last clear
		uint32 reversedDraws{}; // where the far plane is 0
		uint32 allDraws{}; // that test it, in this frame
		uint32 lastDraws{}; // in the last frame
		uint32 copyDraws{}; // where its sibling has a copy from before a clear
		bool copyIsReversed{};
		// the largest viewport
		float x{}, y{}, width{}, height{};
		float minDepth{};
		float maxDepth{};
	};
	struct Read
	{
		bool isPending{};
		bool isOfThisFrame{};
		bool isReversed{};
		uint64 commandBufferId{};
		VkFormat format{};
		float minDepth{};
		float maxDepth{};
	};
	std::vector<Scene> scenes;
	uint32 readDraws{}; // of the scene that was read in this frame
	Read reads[4];
	size_t nextRead{};
	VkBuffer buffer{};
	VkDeviceMemory memory{};
	const uint32* values{};
	float nearest{ USUAL_NEAREST }; // thing in the picture, in distances of the near plane, eased
	static constexpr uint32 MAX_EMPTY_FRAMES = 30; // without a scene until the nearness is forgotten
	uint32 emptyFrames{ MAX_EMPTY_FRAMES };
	bool hasScene() const { return emptyFrames < MAX_EMPTY_FRAMES; }
	bool isReversed{};
};

// VulkanRendererViewWarp.cpp
struct VulkanViewWarp
{
	// a texture that has a scene in it
	struct Carrier
	{
		LatteTexture* texture;
		sint32 slice;
		sint32 mip;
		LatteTexture* depth;
		sint32 depthSlice;
		sint32 depthMip;
		bool isDone{}; // the HUD has begun. Mode Depth: the right view has a picture of its own, or there's none to be had
	};
	struct Pipeline
	{
		class VKRObjectPipeline* pipeline{};
		class VKRObjectRenderPass* renderPass{};
	};
	std::vector<Carrier> carriers; // of this frame
	bool isHud{}; // the draw, or it copies a whole picture: nothing in it moves
	std::unordered_map<VkFormat, Pipeline> pipelines; // by the target's format
	class RendererShaderVk* vertexShader{};
	class RendererShaderVk* pixelShader{};
	VkSampler samplers[2]{}; // nearest, linear
	uint32 draws{};
};
