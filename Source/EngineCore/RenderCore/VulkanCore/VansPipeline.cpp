#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "VansPipeline.h"
#include "VansPipelineCacheService.h"
#include "VansVKDescriptorManager.h"
#include "../../Util/VansLog.h"

namespace
{
	bool CreateLayout(VkDevice device, const std::vector<VkDescriptorSetLayout>& layouts,
		VkShaderStageFlags stages, uint32_t pushSize, VkPipelineLayout& result)
	{
		const VkPushConstantRange range{ stages, 0, pushSize };
		const VkPipelineLayoutCreateInfo desc{
			VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0,
			static_cast<uint32_t>(layouts.size()), layouts.data(), pushSize ? 1u : 0u, pushSize ? &range : nullptr };
		const VkResult rc = VansGraphics::vkCreatePipelineLayout(device, &desc, nullptr, &result);
		if (rc != VK_SUCCESS)
			VANS_LOG_ERROR("Could not create pipeline layout. VkResult: " << rc);
		return rc == VK_SUCCESS;
	}
}

bool VansGraphics::VansVKGraphicsPipeline::CreateGraphicsPipeline(VkDevice logic_device, VansPipelineDescriptorKey key,
	const GraphicsPipeCreateInfo& info, const VansPipelineRuntimeDesc& runtime)
{
	m_Device = logic_device;
	m_DescriptorKey = std::move(key);
	if (!CreateLayout(logic_device, info.descriptorset_layouts, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
		runtime.pushConstantSize, m_VansPipelineLayout))
		return false;

	// All pointer-bearing Vulkan structures are local to this call, including on workers.
	const VkPipelineVertexInputStateCreateInfo vertex{
		VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, nullptr, 0,
		runtime.vertexBindingCount, runtime.vertexBindings.data(),
		runtime.vertexAttributeCount, runtime.vertexAttributes.data() };
	const VkPipelineViewportStateCreateInfo viewport{
		VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, nullptr, 0, 1, &info.viewport, 1, &info.scissor };
	const VkPipelineColorBlendStateCreateInfo blend{
		VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, nullptr, 0, VK_FALSE, VK_LOGIC_OP_COPY,
		static_cast<uint32_t>(info.attachment_blend_states.size()), info.attachment_blend_states.data(),
		{ 1.0f, 1.0f, 1.0f, 1.0f } };
	const VkDynamicState states[]{ VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
	const VkPipelineDynamicStateCreateInfo dynamic{
		VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, nullptr, 0, 2, states };
	const VkGraphicsPipelineCreateInfo create_info{
		VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, nullptr, VK_PIPELINE_CREATE_ALLOW_DERIVATIVES_BIT,
		static_cast<uint32_t>(info.stages.size()), info.stages.data(), &vertex,
		&info.input_assembly_state_create_info, &info.tessellation_state_create_info, &viewport,
		&info.rasterization_state_create_info, &info.multisample_state_create_info,
		&info.depth_and_stencil_state_create_info, &blend, &dynamic,
		m_VansPipelineLayout, runtime.renderPass, runtime.subpass, VK_NULL_HANDLE, -1 };
	auto cacheAccess = VansPipelineCacheService::AcquireForDevice(logic_device);

	VkResult result = VansGraphics::vkCreateGraphicsPipelines(
		logic_device, 
		cacheAccess.GetHandle(),
		1,
		&create_info, nullptr, &m_GraphicsPipeline);
	if (VK_SUCCESS != result) 
	{
		VANS_LOG_ERROR("Could not create a graphics pipeline.");
		return false;
	}
	cacheAccess.NotifyPipelineCreated(VansPipelineCachePipelineKind::Graphics);
	return true;
}

void VansGraphics::VansVKGraphicsPipeline::BindGraphicsPipeline(VkCommandBuffer& command_buffer)
{
	VansGraphics::vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, m_GraphicsPipeline);
}

void VansGraphics::VansVKGraphicsPipeline::DestroyPipeline(VkDevice& logic_device)
{
	if (VK_NULL_HANDLE != m_GraphicsPipeline)
	{
		VansGraphics::vkDestroyPipeline(logic_device, m_GraphicsPipeline, nullptr);
		m_GraphicsPipeline = VK_NULL_HANDLE;
	}
}

void VansGraphics::VansVKGraphicsPipeline::DestroyPipelineLayout(VkDevice& logic_device)
{
	if (VK_NULL_HANDLE != m_VansPipelineLayout)
	{
		VansGraphics::vkDestroyPipelineLayout(logic_device, m_VansPipelineLayout, nullptr);
		m_VansPipelineLayout = VK_NULL_HANDLE;
	}
}

bool VansGraphics::VansVKComputePipeline::CreateComputePipeline(VkDevice logic_device, VansPipelineDescriptorKey key, VkShaderModule module,
	const std::vector<VkDescriptorSetLayout>& layouts, uint32_t pushSize)
{
	m_Device = logic_device;
	m_DescriptorKey = std::move(key);
	if (!CreateLayout(logic_device, layouts, VK_SHADER_STAGE_COMPUTE_BIT, pushSize, m_VansPipelineLayout))
		return false;

	const VkComputePipelineCreateInfo compute_pipeline_create_info{
		VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, nullptr, 0,
		{ VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, module, "main", nullptr },
		m_VansPipelineLayout, VK_NULL_HANDLE, -1 };
	auto cacheAccess = VansPipelineCacheService::AcquireForDevice(logic_device);
	VkResult result = VansGraphics::vkCreateComputePipelines(
		logic_device, cacheAccess.GetHandle(), 1, &compute_pipeline_create_info, nullptr, &m_ComputePipeline);
	if (VK_SUCCESS != result) 
	{
		VANS_LOG_ERROR("Could not create compute pipeline.");
		return false;
	}
	cacheAccess.NotifyPipelineCreated(VansPipelineCachePipelineKind::Compute);
	return true;
}

void VansGraphics::VansVKComputePipeline::BindComputePipeline(VkCommandBuffer& command_buffer)
{
	VansGraphics::vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, m_ComputePipeline);
}

void VansGraphics::VansVKComputePipeline::DestroyPipeline(VkDevice& logic_device)
{
	if (VK_NULL_HANDLE != m_ComputePipeline)
	{
		VansGraphics::vkDestroyPipeline(logic_device, m_ComputePipeline, nullptr);
		m_ComputePipeline = VK_NULL_HANDLE;
	}
}

void VansGraphics::VansVKComputePipeline::DestroyPipelineLayout(VkDevice& logic_device)
{
	if (VK_NULL_HANDLE != m_VansPipelineLayout)
	{
		VansGraphics::vkDestroyPipelineLayout(logic_device, m_VansPipelineLayout, nullptr);
		m_VansPipelineLayout = VK_NULL_HANDLE;
	}
}

void VansGraphics::VansVKComputePipeline::DispatchCompute(VkCommandBuffer& command_buffer, int x, int y, int z)
{
	VansGraphics::vkCmdDispatch(command_buffer, x, y, z);
}

bool VansGraphics::VansVKRayTracingPipeline::CreateRayTracingPipeline(VkDevice logic_device, VansPipelineDescriptorKey key,
	const std::vector<VkRayTracingShaderGroupCreateInfoKHR>& shaderGroupCreateInfo,
	const std::vector<VkPipelineShaderStageCreateInfo>& shaderStageCreateInfo,
	const std::vector<VkDescriptorSetLayout>& layouts, uint32_t pushSize)
{
	m_Device = logic_device;
	m_DescriptorKey = std::move(key);
	constexpr auto stages = VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_ANY_HIT_BIT_KHR |
		VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR | VK_SHADER_STAGE_MISS_BIT_KHR;
	if (!CreateLayout(logic_device, layouts, stages, pushSize, m_RayTracingLayout))
		return false;

	//创建SBT ： shader binding table
	//shader binding table就是一个装了若干shader group handle的buffer , 不同场景下会有不同的shader的组合
	//intersection shader，any hit shader和closest hit shader三个shader是紧密关联在一起的，它们会打包成一个shader group并形成一个handle
	//其它类型的shader(如ray generation和miss)则都是general shader，它们一个shader对应一个shader group

	//创建管线
	VkRayTracingPipelineCreateInfoKHR pipelineInfo{};
	pipelineInfo.sType = VK_STRUCTURE_TYPE_RAY_TRACING_PIPELINE_CREATE_INFO_KHR;
	pipelineInfo.stageCount = static_cast<uint32_t>(shaderStageCreateInfo.size());
	pipelineInfo.pStages = shaderStageCreateInfo.data();
	pipelineInfo.groupCount = static_cast<uint32_t>(shaderGroupCreateInfo.size());
	pipelineInfo.pGroups = shaderGroupCreateInfo.data();
	pipelineInfo.maxPipelineRayRecursionDepth = 1;
	pipelineInfo.layout = m_RayTracingLayout;

	auto cacheAccess = VansPipelineCacheService::AcquireForDevice(logic_device);
	VkResult result = VansGraphics::vkCreateRayTracingPipelinesKHR(logic_device, VK_NULL_HANDLE, cacheAccess.GetHandle(), 1, &pipelineInfo, nullptr, &m_RayTracingPipeline);
	if (VK_SUCCESS != result)
	{
		VANS_LOG_ERROR("Could not create ray tracing pipeline. VkResult: " << result
			<< " stageCount=" << pipelineInfo.stageCount
			<< " groupCount=" << pipelineInfo.groupCount);
		return false;
	}
	cacheAccess.NotifyPipelineCreated(VansPipelineCachePipelineKind::RayTracing);
	return true;
}

VkResult VansGraphics::VansVKRayTracingPipeline::GetShaderGroupHandles(VkDevice& logic_device, uint32_t firstGroup, uint32_t groupCount, size_t dataSize, void* data) const
{
	return VansGraphics::vkGetRayTracingShaderGroupHandlesKHR(
		logic_device,
		m_RayTracingPipeline,
		firstGroup,
		groupCount,
		dataSize,
		data);
}

void VansGraphics::VansVKRayTracingPipeline::DestroyPipeline(VkDevice& logic_device)
{
	if (VK_NULL_HANDLE != m_RayTracingPipeline)
	{
		VansGraphics::vkDestroyPipeline(logic_device, m_RayTracingPipeline, nullptr);
		m_RayTracingPipeline = VK_NULL_HANDLE;
	}
}

void VansGraphics::VansVKRayTracingPipeline::DestroyPipelineLayout(VkDevice& logic_device)
{
	if (VK_NULL_HANDLE != m_RayTracingLayout)
	{
		VansGraphics::vkDestroyPipelineLayout(logic_device, m_RayTracingLayout, nullptr);
		m_RayTracingLayout = VK_NULL_HANDLE;
	}
}
