#pragma once
#include <initializer_list>
#include <vector>
#if defined _WIN32
#define VK_USE_PLATFORM_WIN32_KHR
#elif defined __linux

#endif
#include "vulkan/vulkan.h"
#include "VansPipeline.h"

namespace VansGraphics
{
	struct CommandBufferCreateParams
	{
		VkCommandPoolCreateFlags pool_params;
		VkCommandBufferLevel commandbuffer_level;
		uint32_t commandbuffer_count;
	};

	struct WaitSemaphoreInfo 
	{
		VkSemaphore semaphore;
		VkPipelineStageFlags waiting_stage;
		uint64_t value = 0;
		bool timeline = false;
	};

	struct SignalSemaphoreInfo
	{
		VkSemaphore semaphore;
		uint64_t value = 0;
		bool timeline = false;
	};

	struct CommandBufferInheritanceInfo
	{
		VkRenderPass renderPass = VK_NULL_HANDLE;
		uint32_t subpass = 0;
		VkFramebuffer framebuffer = VK_NULL_HANDLE;
		VkBool32 occlusionQueryEnable = VK_FALSE;
		VkQueryControlFlags queryFlags = 0;
		VkQueryPipelineStatisticFlags pipelineStatistics = 0;
	};

	//用于多线程record commandbuffer
	struct BufferTransition;
	struct ImageTransition;
	class VansVKBuffer;
	class VansVKImage;
	class VansMesh;
	class VansVKDevice;
	class VansGraphicsShader;
	class VansComputeShader;
	class VansVKGraphicsPipeline;
	class VansVKComputePipeline;
	class VansVKRayTracingPipeline;



	class VansVKCommandBuffer
	{
		friend class VansVKMemoryManager;

	public:
		bool CreateVulkanCommandBuffer(VansVKDevice& device, uint32_t queue_family, CommandBufferCreateParams& buffer_create_info);
	
		void DestroyVulkanCommandBuffer(VkDevice& logical_device);

		bool BeginCommandBufferRecord(VkCommandBufferUsageFlags commandBufferUsage);

		bool BeginSecondaryCommandBufferRecord(
			VkCommandBufferUsageFlags commandBufferUsage,
			const CommandBufferInheritanceInfo& inheritanceInfo);

		bool EndCommandBufferRecord();

		bool ResetCommandBuffer(bool release_buffer_memory);

		bool ResetEvent(VkEvent eventHandle);

		void SetEvent(VkEvent eventHandle, VkPipelineStageFlags stageMask);

		void WaitEvents(
			const std::vector<VkEvent>& events,
			VkPipelineStageFlags srcStageMask,
			VkPipelineStageFlags dstStageMask,
			const std::vector<VkMemoryBarrier>& memoryBarriers = {},
			const std::vector<VkBufferMemoryBarrier>& bufferMemoryBarriers = {},
			const std::vector<VkImageMemoryBarrier>& imageMemoryBarriers = {});

		VkCommandBuffer& GetVKCommandBuffer() { return m_VansVKCommandBuffer; }

		VansVKCommandBuffer()
			: m_CommandBufferFinishSubmitFence(VK_NULL_HANDLE)
			, m_VansVKCommandPool(VK_NULL_HANDLE)
			, m_VansVKCommandBuffer(VK_NULL_HANDLE)
			, m_VansVKDevice(VK_NULL_HANDLE)
		{ }

		VansVKCommandBuffer(const VansVKCommandBuffer&) = delete;
		VansVKCommandBuffer& operator=(const VansVKCommandBuffer&) = delete;
		VansVKCommandBuffer(VansVKCommandBuffer&&) noexcept = default;
		VansVKCommandBuffer& operator=(VansVKCommandBuffer&&) noexcept = default;

	public :
		void ClearColor(VansVKImage& image, const VkClearColorValue& value);

		void ClearColorImage(VansVKImage& image, VkImageLayout layout, const VkClearColorValue& value,
			uint32_t layerCount = 1, uint32_t mipCount = 1);

		void ClearMRTColor(const std::vector<VansVKImage>& images, const std::vector<VkClearColorValue>& values);

		void ClearDepthStencil(VansVKImage& image, const VkClearDepthStencilValue& value);

		//用于subpass中对attachment进行clear,只能应用于renderpass中
		void ClearAttachment(const VkClearAttachment& attachment, const VkClearRect& rect);


		void BindMesh(VansMesh& mesh, uint32_t fist_bind, GlobalStateData& global_state_data);

		//确保pipeLine已经创建
		VansVKGraphicsPipeline* EnsureGraphicsShader(VansGraphicsShader& shader, GlobalStateData& global_state_data,const std::vector<VkDescriptorSetLayout>& descriptorset_layouts);

		void EnsureComputeShader(VansComputeShader& shader, const std::vector<VkDescriptorSetLayout>& descriptorset_layouts);

		void UpdatePushConstants(VansVKGraphicsPipeline& pipeline, VkShaderStageFlags flags, uint32_t offset, uint32_t size, const void* data);

		void SetViewport(uint32_t firstViewport, std::initializer_list<VkViewport> viewports);

		//设置在viewport中的裁剪区域
		//The viewport defines a part of an attachment (image) to which the clip's space will be
		//mapped.The scissor test allows us to additionally confine a drawing to the specified
		//rectangle within the specified viewport dimensions
		void SetScissor(uint32_t firstScissor, std::initializer_list<VkRect2D> scissors);

		void BeginRenderPass(const VkRenderPassBeginInfo& render_pass_begin_info, VkSubpassContents contents = VK_SUBPASS_CONTENTS_INLINE);

		void NextSubpass(VkSubpassContents contents = VK_SUBPASS_CONTENTS_INLINE);

		void EndRenderPass();

		void SetLineWidth(float line_width);

		//Depth bias modifies the calculated depth value--the value used during the depth test and
		//stored in a depth
		void SetDepthBias(float constant_factor, float clamp, float slope_factor);

		//如果pipeline是dynamic的从外部设置
		void SetBlendConstants(float blend_constants[4]);

		//绘制
		void DrawMesh(VansMesh& mesh, VansGraphicsShader& shader, uint32_t instance_count);
		void DrawMesh(VansMesh& mesh, VansVKGraphicsPipeline& pipeline, uint32_t instance_count);

		//dispatch
		void DispatchCompute(VansComputeShader& shader, uint32_t x_size, uint32_t y_size, uint32_t z_size, const std::vector<VkDescriptorSet>& descriptor_sets);
		void DispatchCompute(VansComputeShader& shader, uint32_t x_size, uint32_t y_size, uint32_t z_size,
			const std::vector<VkDescriptorSet>& descriptor_sets, const void* pushConstantData, uint32_t pushConstantSize);
		void DispatchComputeIndirect(VansComputeShader& shader, VkBuffer indirectBuffer, VkDeviceSize indirectOffset,
			const std::vector<VkDescriptorSet>& descriptor_sets, const void* pushConstantData = nullptr, uint32_t pushConstantSize = 0);

		//blit
		void BlitImage(VansVKImage& source, int source_mip, VansVKImage& target, int target_mip);

		// GPU 图像区域拷贝/缩放，供数组层或指定 mip 更新使用。
		void CopyImageRegions(VansVKImage& source, VkImageLayout sourceLayout,
			VansVKImage& target, VkImageLayout targetLayout,
			const std::vector<VkImageCopy>& copyRegions);

		void BlitImageRegions(VansVKImage& source, VkImageLayout sourceLayout,
			VansVKImage& target, VkImageLayout targetLayout,
			const std::vector<VkImageBlit>& blitRegions,
			VkFilter filter = VK_FILTER_LINEAR);

		void BlitImageRegions(VkImage source, VkImageLayout sourceLayout,
			VkImage target, VkImageLayout targetLayout,
			const std::vector<VkImageBlit>& blitRegions,
			VkFilter filter = VK_FILTER_LINEAR);

		void ExecuteSecondaryCommandBuffer(std::vector<VkCommandBuffer>& secondary_command_buffers);

		void BuildAccelerationStructures(VkAccelerationStructureBuildGeometryInfoKHR* buildInfo, const VkAccelerationStructureBuildRangeInfoKHR* rangeInfo);
		void BuildAccelerationStructures(VkAccelerationStructureBuildGeometryInfoKHR* buildInfo, const VkAccelerationStructureBuildRangeInfoKHR* const* rangeInfos);
		
		void BindGraphicsPipeline(VansVKGraphicsPipeline& graphicsPipeline);
		void BindGraphicsPipeline(VkPipeline graphicsPipeline, VkPipelineLayout pipelineLayout);
        void BindPreparedGraphicsPipeline(VkPipeline graphicsPipeline,VkPipelineLayout pipelineLayout);
        void BindPreparedGraphicsDescriptorSets(VkPipelineLayout layout,const std::vector<VkDescriptorSet>& sets);

		void BindComputePipeline(VansVKComputePipeline& computePipeline);

		void BindRayTracingPipeline(VansVKRayTracingPipeline& rayTracingPipeline);

		void BindRayTracingDescriptorSets(
			VansVKRayTracingPipeline& rayTracingPipeline,
			uint32_t firstSet,
			const std::vector<VkDescriptorSet>& descriptorSets,
			const std::vector<uint32_t>& dynamicOffsets = {});

		void UpdateRayTracingPushConstants(
			VansVKRayTracingPipeline& rayTracingPipeline,
			VkShaderStageFlags flags,
			uint32_t offset,
			uint32_t size,
			const void* data);

        void TraceRaysIndirect(VansVKRayTracingPipeline& rayTracingPipeline, VkDeviceAddress argumentAddress);
		void TraceRays(
			VansVKRayTracingPipeline& rayTracingPipeline,
			uint32_t width,
			uint32_t height,
			uint32_t depth);

		void BindDescriptorSets(VkPipelineBindPoint pipeline_type,
			VansGraphicsShader& shader,
			int index_for_first_set,
			const std::vector<VkDescriptorSet>& descriptor_sets,
			const std::vector<uint32_t>& dynamic_offsets);

		void BindDescriptorSets(VkPipelineBindPoint pipeline_type,
			VansVKGraphicsPipeline& pipeline,
			int index_for_first_set,
			const std::vector<VkDescriptorSet>& descriptor_sets,
			const std::vector<uint32_t>& dynamic_offsets);

		void BindDescriptorSets(VkPipelineBindPoint pipeline_type,
			VkPipelineLayout pipelineLayout,
			int index_for_first_set,
			const std::vector<VkDescriptorSet>& descriptor_sets,
			const std::vector<uint32_t>& dynamic_offsets);

		// ── Standalone draw / bind helpers (for non-mesh draw like fullscreen passes) ──
		void BindVertexBuffers(uint32_t firstBinding, uint32_t bindingCount, const VkBuffer* buffers, const VkDeviceSize* offsets);

		void BindIndexBuffer(VkBuffer buffer, VkDeviceSize offset, VkIndexType indexType);

		void DrawIndexed(uint32_t indexCount, uint32_t instanceCount, uint32_t firstIndex, int32_t vertexOffset, uint32_t firstInstance);

		void Draw(uint32_t vertexCount, uint32_t instanceCount, uint32_t firstVertex, uint32_t firstInstance);

		// ── Indirect draw ──
		void DrawIndexedIndirect(VkBuffer buffer, VkDeviceSize offset, uint32_t drawCount, uint32_t stride);

		// ── Buffer copy (GPU-side) ──
		void CopyBufferRegions(VkBuffer srcBuffer, VkBuffer dstBuffer, const std::vector<VkBufferCopy>& regions);
		void CopyBuffer(VkBuffer srcBuffer, VkBuffer dstBuffer, VkDeviceSize srcOffset, VkDeviceSize dstOffset, VkDeviceSize size);

		void FillBuffer(VkBuffer buffer, VkDeviceSize offset, VkDeviceSize size, uint32_t data);
		// 记录少量动态 SSBO 数据；命令保存输入副本，不等待 GPU、不创建临时提交。
		bool UpdateBuffer(VkBuffer buffer, VkDeviceSize offset, VkDeviceSize size, const void* data);

		// ── Pipeline barrier ──
		void PipelineBarrier(
			VkPipelineStageFlags srcStageMask,
			VkPipelineStageFlags dstStageMask,
			const std::vector<VkMemoryBarrier>& memoryBarriers = {},
			const std::vector<VkBufferMemoryBarrier>& bufferMemoryBarriers = {},
			const std::vector<VkImageMemoryBarrier>& imageMemoryBarriers = {});

		static bool WaitForFence(VkDevice& device, const VkFence& fence);
		static bool SubmitCommands(VkQueue& queue, VkDevice& device, const std::vector<VkCommandBuffer>& command_buffers, const std::vector<VansGraphics::WaitSemaphoreInfo>& wait_semaphore_infos, const std::vector<VansGraphics::SignalSemaphoreInfo>& signal_semaphores, const VkFence& fence, bool wait_fence = true, VkResult* submit_result = nullptr);

		//同步fence
		//应该每个commandbuffer对象对应一个
		VkFence m_CommandBufferFinishSubmitFence;
		// Call after a third-party renderer records directly into the native buffer.
		void InvalidateExternalBindings() { ResetBindingState(); }
	private:
		VkCommandPool m_VansVKCommandPool;

		VkCommandBuffer m_VansVKCommandBuffer;

		VkDevice m_VansVKDevice;

		VkPipeline m_BoundGraphicsPipeline = VK_NULL_HANDLE;
		VkPipelineLayout m_BoundGraphicsPipelineLayout = VK_NULL_HANDLE;
		std::vector<VkDescriptorSet> m_BoundGraphicsDescriptorSets;
		std::vector<uint32_t> m_BoundGraphicsDynamicOffsets;
		VkBuffer m_BoundVertexBuffer = VK_NULL_HANDLE;
		VkDeviceSize m_BoundVertexOffset = 0;
		VkBuffer m_BoundIndexBuffer = VK_NULL_HANDLE;
		VkDeviceSize m_BoundIndexOffset = 0;
		VkIndexType m_BoundIndexType = VK_INDEX_TYPE_UINT32;

		VkPipeline m_BoundComputePipeline = VK_NULL_HANDLE;

		VkPipeline m_BoundRayTracingPipeline = VK_NULL_HANDLE;

		void ResetBindingState();
        template<bool Validate> void BindGraphicsPipelineImpl(VkPipeline pipeline,VkPipelineLayout layout);
        template<bool Validate> void BindDescriptorSetsImpl(VkPipelineBindPoint bindPoint,VkPipelineLayout layout,
            int firstSet,const std::vector<VkDescriptorSet>& sets,const std::vector<std::uint32_t>& offsets);


	};

		//vk中不要在多线中中对同一个object进行修改，例如
}
