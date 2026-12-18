#pragma once
#if defined _WIN32
#define VK_USE_PLATFORM_WIN32_KHR
#elif defined __linux

#endif
#include "vulkan/vulkan.h"
#include <cstddef>
#include <functional>
#include <memory>
#include <vector>

#include "VansVKImage.h"
#include "VansPipelineDescriptor.h"
#include "VansVKBuffer.h"

namespace Vans { class VansJobGroup; }

namespace VansGraphics
{
    class VansVKRenderPass;

	//全局的绘制参数
	struct GlobalStateData 
	{
		//multisample
		VkSampleCountFlagBits                   rasterizationSamples;
		//是否支持fs在每个sample位置invocation，shader中可以通过sampleId
		VkBool32                                sampleShadingEnable;
		float                                   minSampleShading;
		VkSampleMask*						    pSampleMask;
		VkRenderPass							currentRenderPass;
        const VansVKRenderPass* renderPassOwner=nullptr;
		uint32_t								currentSubpass;
		//vb数据
		//attribute data
		const std::vector<VkVertexInputAttributeDescription>* vertexInputAttributeDescriptions;
		//vertex bind data
		const std::vector<VkVertexInputBindingDescription>* vertexInputBindingDescriptions;
		
		VkViewport								viewport;
		VkRect2D								scissor;
		int										cascadeIndex;
		GlobalStateData() :
			rasterizationSamples(VK_SAMPLE_COUNT_1_BIT),
			sampleShadingEnable(VK_FALSE),
			minSampleShading(1.0f),
			pSampleMask(nullptr),
			currentRenderPass(VK_NULL_HANDLE),
			currentSubpass(0),
			vertexInputAttributeDescriptions(nullptr),
			vertexInputBindingDescriptions(nullptr),
			cascadeIndex(-1)
		{
		};
	};

	//shader独立的绘制参数
    struct VansGraphicsDrawContextKey final
    {
        const VansVKRenderPass* owner=nullptr;
        VkRenderPass renderPass=VK_NULL_HANDLE;
        std::uint32_t subpass=0;
        VkSampleCountFlagBits samples=VK_SAMPLE_COUNT_1_BIT;
        VkBool32 sampleShading=VK_FALSE;
        bool Matches(const GlobalStateData& state) const
        {
            return owner==state.renderPassOwner && renderPass==state.currentRenderPass && subpass==state.currentSubpass &&
                samples==state.rasterizationSamples && sampleShading==state.sampleShadingEnable;
        }
        void Adopt(const GlobalStateData& state)
        {
            owner=state.renderPassOwner;renderPass=state.currentRenderPass;subpass=state.currentSubpass;
            samples=state.rasterizationSamples;sampleShading=state.sampleShadingEnable;
        }
    };
	struct DrawStateData
	{
		//input_assembly
		VkPrimitiveTopology							primitiveTopology;
		VkBool32									primitiveRestartEnable;

		//tess
		uint32_t									patchControlPoints;

		//rasterization
		VkBool32									depthClampEnable;
		VkBool32									rasterizerDiscardEnable;
		VkPolygonMode								polygonMode;
		VkCullModeFlags								cullMode;
		VkFrontFace									frontFace;
		VkBool32									depthBiasEnable;
		float										depthBiasConstantFactor;
		float										depthBiasClamp;
		float										depthBiasSlopeFactor;
		float										lineWidth;

		//multiesample
		VkBool32									alphaToCoverageEnable;
		VkBool32									alphaToOneEnable;

		//depth
		VkBool32									depthTestEnable;
		VkBool32									depthWriteEnable;
		VkCompareOp									depthCompareOp;
		VkBool32									depthBoundsTestEnable;
		VkBool32									stencilTestEnable;
		VkStencilOpState							front;
		VkStencilOpState							back;
		float										minDepthBounds;
		float										maxDepthBounds;

		//blend
		VkBool32									enableAlphaBlend;
		// 贴花 MRT 混合：3 个颜色附件均开启 Alpha Blend，GBuffer1 写入掩码仅含 R+G
		VkBool32									enableDecalBlend;
		VkBool32									enableAdditiveBlend;
		VkBool32								enablePremultipliedAlphaBlend;
		uint32_t								additiveBlendAttachmentMask;

		DrawStateData():
			primitiveTopology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST),
			primitiveRestartEnable(VK_FALSE),
			patchControlPoints(1),
			depthClampEnable(VK_FALSE),
			rasterizerDiscardEnable(VK_FALSE),
			polygonMode(VK_POLYGON_MODE_FILL),
			cullMode(VK_CULL_MODE_BACK_BIT),
			frontFace(VK_FRONT_FACE_COUNTER_CLOCKWISE),
			depthBiasEnable(VK_FALSE),
			depthBiasConstantFactor(0.0f),
			depthBiasClamp(0.0f),
			depthBiasSlopeFactor(0.0f),
			lineWidth(1.0f),
			alphaToCoverageEnable(VK_FALSE),
			alphaToOneEnable(VK_FALSE),
			depthTestEnable(VK_TRUE),
			depthWriteEnable(VK_TRUE),
			depthCompareOp(VK_COMPARE_OP_LESS),
			depthBoundsTestEnable(VK_FALSE),
			stencilTestEnable(VK_FALSE),
			front(),
			back(),
			minDepthBounds(0.0f),
			maxDepthBounds(1.0f),
			enableAlphaBlend(VK_FALSE),
			enableDecalBlend(VK_FALSE),
			enableAdditiveBlend(VK_FALSE),
			enablePremultipliedAlphaBlend(VK_FALSE),
			additiveBlendAttachmentMask(0)
		{}
	};

	struct GraphicsPipeCreateInfo
	{
		std::vector<VkPipelineShaderStageCreateInfo> stages;
		VkViewport viewport;
		VkRect2D scissor;
		VkPipelineInputAssemblyStateCreateInfo input_assembly_state_create_info;

		VkPipelineTessellationStateCreateInfo tessellation_state_create_info;

		VkPipelineRasterizationStateCreateInfo rasterization_state_create_info;

		VkPipelineMultisampleStateCreateInfo multisample_state_create_info;

		VkPipelineDepthStencilStateCreateInfo depth_and_stencil_state_create_info;

		std::vector<VkPipelineColorBlendAttachmentState> attachment_blend_states;

		std::vector<VkDescriptorSetLayout>			descriptorset_layouts;

	};

	class VansVKGraphicsPipeline
	{
		friend class VansVKCommandBuffer;
	private:

		VkPipelineLayout m_VansPipelineLayout = VK_NULL_HANDLE;

		VkPipeline m_GraphicsPipeline = VK_NULL_HANDLE;

		VkDevice m_Device = VK_NULL_HANDLE;

		VansPipelineDescriptorKey m_DescriptorKey;

		void BindGraphicsPipeline(VkCommandBuffer& command_buffer);

	public:
		bool CreateGraphicsPipeline(VkDevice device, VansPipelineDescriptorKey key,
			const GraphicsPipeCreateInfo& info, const VansPipelineRuntimeDesc& runtime);


		const VansPipelineDescriptorKey& GetDescriptorKey() const { return m_DescriptorKey; }

		void DestroyPipeline(VkDevice& logic_device);

		void DestroyPipelineLayout(VkDevice& logic_device);

		~VansVKGraphicsPipeline()
		{
			DestroyPipelineLayout(m_Device);
			DestroyPipeline(m_Device);
		}
	
		VkPipeline GetNativePipeline() const { return m_GraphicsPipeline; }
		VkPipelineLayout GetNativePipelineLayout() const { return m_VansPipelineLayout; }
	};

	// One frame-owned build. Only the render thread accesses the pipeline registry.
	class VansPipelineBuild final
	{
	public:
		VansPipelineBuild() = default;
		VansPipelineBuild(const VansPipelineBuild&) = delete;
		VansPipelineBuild& operator=(const VansPipelineBuild&) = delete;
		~VansPipelineBuild();
		void Publish();

	private:
		friend class VansGraphicsShader;
		friend class VansComputeShader;
		template<class Pipeline, class Create, class Store>
		void Start(Create create, Store store);
		std::function<void()> m_Publish;
		std::shared_ptr<Vans::VansJobGroup> m_Job;
	};

	class VansVKComputePipeline
	{
		friend class VansVKCommandBuffer;
		//Compute pipelines cannot be used inside render passes.
	private:

		VkPipeline m_ComputePipeline = VK_NULL_HANDLE;

		VkPipelineLayout m_VansPipelineLayout = VK_NULL_HANDLE;

		VkDevice m_Device = VK_NULL_HANDLE;

		VansPipelineDescriptorKey m_DescriptorKey;

		void BindComputePipeline(VkCommandBuffer& command_buffer);

	public:
		bool CreateComputePipeline(VkDevice logic_device, VansPipelineDescriptorKey key, VkShaderModule module,
			const std::vector<VkDescriptorSetLayout>& layouts, uint32_t pushSize);
		
		const VansPipelineDescriptorKey& GetDescriptorKey() const { return m_DescriptorKey; }
		
		void DestroyPipeline(VkDevice& logic_device);

		void DestroyPipelineLayout(VkDevice& logic_device);

		void DispatchCompute(VkCommandBuffer& command_buffer, int x, int y, int z);

		~VansVKComputePipeline()
		{
			DestroyPipelineLayout(m_Device);
			DestroyPipeline(m_Device);
		}
	};

	class VansVKRayTracingPipeline
	{
		friend class VansVKCommandBuffer;
		friend class VansRayTracingShader;
		friend class VansRayTracing;
		//Compute pipelines cannot be used inside render passes.
	private:

		VkPipeline m_RayTracingPipeline = VK_NULL_HANDLE;

		VkPipelineLayout m_RayTracingLayout = VK_NULL_HANDLE;

		VkDevice m_Device = VK_NULL_HANDLE;

		VansPipelineDescriptorKey m_DescriptorKey;

	private:

		VkStridedDeviceAddressRegionKHR m_RaygenShaderBindingTable{};

		VkStridedDeviceAddressRegionKHR m_MissShaderBindingTable{};

		VkStridedDeviceAddressRegionKHR m_HitShaderBindingTable{};

		VkStridedDeviceAddressRegionKHR m_CallableShaderBindingTable{}; // 未使用
        VansVKBuffer m_ShaderBindingTable;

	public:

		bool CreateRayTracingPipeline(VkDevice logic_device, VansPipelineDescriptorKey key,
			const std::vector<VkRayTracingShaderGroupCreateInfoKHR>& shaderGroupCreateInfo,
			const std::vector<VkPipelineShaderStageCreateInfo>& shaderStageCreateInfo,
			const std::vector<VkDescriptorSetLayout>& layouts, uint32_t pushSize);

		const VansPipelineDescriptorKey& GetDescriptorKey() const { return m_DescriptorKey; }

		VkResult GetShaderGroupHandles(VkDevice& logic_device, uint32_t firstGroup, uint32_t groupCount, size_t dataSize, void* data) const;

		void DestroyPipeline(VkDevice& logic_device);

		void DestroyPipelineLayout(VkDevice& logic_device);

		~VansVKRayTracingPipeline()
		{
            m_ShaderBindingTable.DestroyVulkanBuffer(m_Device);
			DestroyPipelineLayout(m_Device);
			DestroyPipeline(m_Device);
		}
	};
}
