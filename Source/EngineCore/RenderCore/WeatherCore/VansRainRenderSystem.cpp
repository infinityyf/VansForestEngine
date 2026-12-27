#include "VansRainRenderSystem.h"

#include "../VansScene.h"
#include "VansSurfaceWeather.h"
#include "../VansShaderManager.h"
#include "../VulkanCore/VansDescriptorSetLayouts.h"
#include "../VulkanCore/VansRenderPass.h"
#include "../VulkanCore/VansShader.h"
#include "../VulkanCore/VansTexture.h"
#include "../VulkanCore/VansVKDevice.h"
#include "../VulkanCore/VansVKCommandBuffer.h"
#include "../VulkanCore/VansVKDescriptorManager.h"
#include "../../Util/VansLog.h"
#include "../../Util/VansProfiler.h"


namespace VansGraphics
{
VansRainRenderSystem::~VansRainRenderSystem()
{
	Shutdown();
}

bool VansRainRenderSystem::Initialize(VansScene& scene)
{
	Shutdown();
	m_Scene = &scene;
	const auto& programs = VansShaderManager::Get();
	m_StreakShader = programs.FindGraphicsShader("RainStreak");
	m_SplashShader = programs.FindGraphicsShader("RainSplash");
	m_StreakSourceShader = programs.FindGraphicsShader("RainStreakSource");
	m_SplashSourceShader = programs.FindGraphicsShader("RainSplashSource");
	m_SurfaceRippleShader = programs.FindComputeShader("SurfaceWeatherRipple");
	auto* device = scene.GetRuntimeResourceDevice();
	if (!m_StreakShader || !m_SplashShader || !m_SurfaceRippleShader ||
		(device && device->GetShaderTarget().features.capture && (!m_StreakSourceShader || !m_SplashSourceShader)))
	{
		VANS_LOG_ERROR("[Rain] Precipitation shaders are unavailable");
		Shutdown();
		return false;
	}
	if (device == nullptr || !m_SurfaceRippleImage.CreateVulkanImage(
		device->GetLogicDevice(), { SurfaceRippleResolution, SurfaceRippleResolution, 1 },
		VK_FORMAT_R16G16B16A16_SFLOAT, 1, 1, VK_IMAGE_TYPE_2D,
		VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
		VK_SAMPLE_COUNT_1_BIT, false, false, true, VK_SAMPLER_ADDRESS_MODE_REPEAT))
	{
		VANS_LOG_ERROR("[Rain] Failed to create shared surface-ripple normal texture");
		Shutdown();
		return false;
	}
	// 在发布采样描述符之前初始化干燥表面所用的中性法线。
	auto& initialization = device->GetImmediateGraphicsCommandBuffer();
	if (!initialization.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT))
	{
		Shutdown();
		return false;
	}
	m_SurfaceRippleImage.SetImageMemoryBarrier(initialization, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
		VK_PIPELINE_STAGE_TRANSFER_BIT, { m_SurfaceRippleImage.GetImage(), 0, VK_ACCESS_TRANSFER_WRITE_BIT,
			VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_QUEUE_FAMILY_IGNORED,
			VK_QUEUE_FAMILY_IGNORED, VK_IMAGE_ASPECT_COLOR_BIT });
	VkClearColorValue neutral{};
	neutral.float32[1] = neutral.float32[3] = 1.0f;
	initialization.ClearColorImage(m_SurfaceRippleImage, VK_IMAGE_LAYOUT_GENERAL, neutral);
	m_SurfaceRippleImage.SetImageMemoryBarrier(initialization, VK_PIPELINE_STAGE_TRANSFER_BIT,
		VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
		{ m_SurfaceRippleImage.GetImage(), VK_ACCESS_TRANSFER_WRITE_BIT,
			VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_GENERAL,
			VK_IMAGE_LAYOUT_GENERAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, VK_IMAGE_ASPECT_COLOR_BIT });
	if (!initialization.EndCommandBufferRecord() ||
		!VansVKCommandBuffer::SubmitCommands(device->GetGraphicsQueue(), device->GetLogicDevice(),
			{ initialization.GetVKCommandBuffer() }, {}, {}, initialization.m_CommandBufferFinishSubmitFence) ||
		!initialization.ResetCommandBuffer(false))
	{
		VANS_LOG_ERROR("[Rain] Failed to initialize neutral surface-ripple normal");
		Shutdown();
		return false;
	}

	if (!VansDescriptorSetLayoutFactory::CreateAndAllocate_Custom({
		{ 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
		{ 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr }
	}, m_SurfaceRippleLayout, m_SurfaceRippleSets) || m_SurfaceRippleSets.empty())
	{
		VANS_LOG_ERROR("[Rain] Failed to allocate surface-ripple descriptor set");
		Shutdown();
		return false;
	}

	const VkShaderStageFlags positionStages =
		VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
	const std::vector<VkDescriptorSetLayoutBinding> bindings = {
		{ 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, positionStages, nullptr },
		{ 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr },
		{ 2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
		{ 3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
		{ 4, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
		{ 5, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr }
	};
	if (!VansDescriptorSetLayoutFactory::CreateAndAllocate_Custom(
		bindings, m_PassLayout, m_PassSets,
		VansCommandRecordingConfig::MaximumFramesInFlight) ||
		m_PassSets.size() != VansCommandRecordingConfig::MaximumFramesInFlight)
	{
		VANS_LOG_ERROR("[Rain] Failed to allocate precipitation descriptor set");
		Shutdown();
		return false;
	}
	m_Layouts = { scene.GetGlobalDescriptorSetLayout(), m_PassLayout };
	m_Sets = { scene.GetGlobalDescriptorSet(), m_PassSets.front() };
	if (!RebindSceneTextures())
	{
		Shutdown();
		return false;
	}
	return true;
}

bool VansRainRenderSystem::RebindSceneTextures()
{
	if (!m_Scene || m_PassSets.empty())
		return false;
	auto* descriptorManager = VansVKDescriptorManager::GetInstance();
	auto* renderPassManager = VansRenderPassManager::GetInstance();
	if (!descriptorManager || !renderPassManager)
		return false;
	auto* rainLayer = static_cast<VansTexture*>(m_Scene->GetTextureAsset("rainLayerTexture"));
	auto* splashAtlas = static_cast<VansTexture*>(m_Scene->GetTextureAsset("rainSplashAtlas"));
	if (rainLayer == nullptr || splashAtlas == nullptr)
	{
		VANS_LOG_ERROR("[Rain] Built-in rain layer or splash atlas texture is unavailable");
		return false;
	}
	auto* rippleSeed = static_cast<VansTexture*>(m_Scene->GetTextureAsset("rainRippleSeed"));
	if (rippleSeed == nullptr || m_SurfaceRippleSets.empty())
	{
		VANS_LOG_ERROR("[Rain] Built-in ripple seed texture is unavailable");
		return false;
	}

	descriptorManager->BeginDescriptorUpdate();
	for (VkDescriptorSet passSet : m_PassSets)
	{
		auto writeImage = [&](std::uint32_t binding, VansVKImage& image)
		{
			descriptorManager->WriteImageDescriptor(passSet, binding,
				VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
				{{ image.GetSampler(), image.GetImageView(),
					VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }});
		};
		writeImage(0, renderPassManager->GetGbuffer2(0));
		writeImage(1, renderPassManager->GetNormal(0));
		writeImage(2, rainLayer->GetImage());
		writeImage(3, splashAtlas->GetImage());
		descriptorManager->WriteImageDescriptor(passSet, 4,
			VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
			{{ renderPassManager->GetCascadeShadowSampler(),
				renderPassManager->GetCascadeShadowArrayView(),
				VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL }});
		descriptorManager->WriteImageDescriptor(passSet, 5,
			VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
			renderPassManager->GetPunctualShadowDescriptorInfos());
	}
	descriptorManager->WriteImageDescriptor(
		m_SurfaceRippleSets.front(), 0,
		VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		{{ rippleSeed->GetImage().GetSampler(), rippleSeed->GetImage().GetImageView(),
			VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }});
	descriptorManager->WriteImageDescriptor(
		m_SurfaceRippleSets.front(), 1,
		VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
		{{ VK_NULL_HANDLE, m_SurfaceRippleImage.GetImageView(), VK_IMAGE_LAYOUT_GENERAL }});
	for (VkDescriptorSet globalSet : m_Scene->GetGlobalDescriptorSets())
	{
		descriptorManager->WriteImageDescriptor(
			globalSet, GLOBAL_BINDING_SURFACE_WEATHER_RIPPLE,
			VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
			{{ m_SurfaceRippleImage.GetSampler(), m_SurfaceRippleImage.GetImageView(),
				VK_IMAGE_LAYOUT_GENERAL }});
	}
	descriptorManager->CommitDescriptorUpdates();
	m_PassTargetSlots.fill(0u);
	m_PassTargetGenerations.fill(renderPassManager->GetGBufferFrameTargetGeneration());
	const auto& rippleInfo = m_SurfaceRippleImage.GetImageCreateInfo();
	VANS_LOG("[Rain] Surface ripple ready: seed=" << rippleSeed->GetWidth()
		<< "x" << rippleSeed->GetHeight() << ", normal=" << rippleInfo.extent.width
		<< "x" << rippleInfo.extent.height << ", mips=" << rippleInfo.mipLevels);
	return true;
}

bool VansRainRenderSystem::SelectFrameDescriptorSets(
	VkDescriptorSet globalSet, std::uint32_t frameSlot,
	std::uint32_t gbufferTargetSlot)
{
	auto* renderPasses = VansRenderPassManager::GetInstance();
	if (globalSet == VK_NULL_HANDLE || renderPasses == nullptr ||
		frameSlot >= m_PassSets.size() ||
		gbufferTargetSlot >= renderPasses->GetGBufferFrameTargetCount())
		return false;
	const std::uint64_t targetGeneration = renderPasses->GetGBufferFrameTargetGeneration();
	if (m_PassTargetSlots[frameSlot] != gbufferTargetSlot ||
		m_PassTargetGenerations[frameSlot] != targetGeneration)
	{
		auto* descriptors = VansVKDescriptorManager::GetInstance();
		if (descriptors == nullptr)
			return false;
		descriptors->BeginDescriptorUpdate();
		const auto writeImage = [&](std::uint32_t binding, VansVKImage& image)
		{
			descriptors->WriteImageDescriptor(m_PassSets[frameSlot], binding,
				VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
				{{ image.GetSampler(), image.GetImageView(),
					VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }});
		};
		writeImage(0, renderPasses->GetGbuffer2(gbufferTargetSlot));
		writeImage(1, renderPasses->GetNormal(gbufferTargetSlot));
		descriptors->CommitDescriptorUpdates();
		m_PassTargetSlots[frameSlot] = gbufferTargetSlot;
		m_PassTargetGenerations[frameSlot] = targetGeneration;
	}
	m_Sets[0] = globalSet;
	m_Sets[1] = m_PassSets[frameSlot];
	return true;
}

void VansRainRenderSystem::Shutdown()
{
	auto* descriptorManager = VansVKDescriptorManager::GetInstance();
	if (descriptorManager && !m_PassSets.empty())
		descriptorManager->DestroyDescriptorSet(m_PassSets);
	if (descriptorManager && !m_SurfaceRippleSets.empty())
		descriptorManager->DestroyDescriptorSet(m_SurfaceRippleSets);
	if (descriptorManager && m_PassLayout != VK_NULL_HANDLE)
		descriptorManager->ReleaseDescriptorSetLayout(m_PassLayout);
	if (descriptorManager && m_SurfaceRippleLayout != VK_NULL_HANDLE)
		descriptorManager->ReleaseDescriptorSetLayout(m_SurfaceRippleLayout);
	if (m_Scene && m_Scene->GetRuntimeResourceDevice() && m_SurfaceRippleImage.HasResources())
		m_SurfaceRippleImage.DestroyVulkanImage(m_Scene->GetRuntimeResourceDevice()->GetLogicDevice());
	m_PassSets.clear();
	m_PassTargetSlots.fill(0u);
	m_PassTargetGenerations.fill(0u);
	m_SurfaceRippleSets.clear();
	m_Layouts.clear();
	m_Sets.clear();
	m_PassLayout = VK_NULL_HANDLE;
	m_SurfaceRippleLayout = VK_NULL_HANDLE;
	m_StreakShader = nullptr;
	m_SplashShader = nullptr;
	m_StreakSourceShader = nullptr;
	m_SplashSourceShader = nullptr;
	m_SurfaceRippleShader = nullptr;
	m_Scene = nullptr;
}

void VansRainRenderSystem::GenerateSurfaceRipple(VansVKCommandBuffer& commandBuffer,
	const VansSurfaceWeatherFrameData& weather)
{
	if (!weather.enabled || weather.normalizedIntensity <= 0.0f)
		return;
	if (!m_Scene || !m_SurfaceRippleShader || m_SurfaceRippleSets.empty() ||
		!m_SurfaceRippleImage.HasResources())
		return;
	VANS_GPU_SCOPE(commandBuffer.GetVKCommandBuffer(), "Surface Weather Ripple");
	VkImageMemoryBarrier toCompute{ VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
	toCompute.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
	toCompute.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
	toCompute.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
	toCompute.newLayout = VK_IMAGE_LAYOUT_GENERAL;
	toCompute.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	toCompute.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	toCompute.image = m_SurfaceRippleImage.GetImage();
	toCompute.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
	commandBuffer.PipelineBarrier(
		VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, {}, {}, { toCompute });
	commandBuffer.EnsureComputeShader(*m_SurfaceRippleShader,
		{ m_Scene->GetGlobalDescriptorSetLayout(), m_SurfaceRippleLayout });
	commandBuffer.DispatchCompute(*m_SurfaceRippleShader,
		(SurfaceRippleResolution + 7u) / 8u, (SurfaceRippleResolution + 7u) / 8u, 1,
		{ m_Scene->GetGlobalDescriptorSet(), m_SurfaceRippleSets.front() });
	VkMemoryBarrier toSurfaceReaders{ VK_STRUCTURE_TYPE_MEMORY_BARRIER };
	toSurfaceReaders.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
	toSurfaceReaders.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
	commandBuffer.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
		VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
		{ toSurfaceReaders });
}

bool VansRainRenderSystem::Render(VansVKCommandBuffer& commandBuffer,
	GlobalStateData& globalState, VansGraphicsShader* streak, VansGraphicsShader* splash)
{
	if (!streak) streak = m_StreakShader;
	if (!splash) splash = m_SplashShader;
	if (!streak || !splash || m_Sets.size() != 2) return false;
	globalState.vertexInputBindingDescriptions = nullptr;
	globalState.vertexInputAttributeDescriptions = nullptr;

	auto drawInstances = [&](VansGraphicsShader& shader,
		std::uint32_t vertexCount, std::uint32_t instanceCount)
	{
		auto* pipeline = commandBuffer.EnsureGraphicsShader(shader, globalState, m_Layouts);
		if (!pipeline) return false;
		commandBuffer.BindGraphicsPipeline(*pipeline);
		commandBuffer.BindDescriptorSets(
			VK_PIPELINE_BIND_POINT_GRAPHICS, *pipeline, 0, m_Sets, {});
		commandBuffer.Draw(vertexCount, instanceCount, 0, 0);
		return true;
	};
	const bool streaksDrawn = drawInstances(*streak, DoubleConeSegments * 6u, 1u);
	return drawInstances(*splash, 6u, MaximumSplashCount) && streaksDrawn;
}

bool VansRainRenderSystem::RecordSource(VansVKCommandBuffer& commandBuffer,
	GlobalStateData& globalState, std::uint32_t firstToken, std::uint32_t sourceMode,const VkRect2D& region)
{
	if (!m_StreakSourceShader || !m_SplashSourceShader || m_Sets.size() != 2)
		return false;
	auto rainState = globalState;
	rainState.vertexInputBindingDescriptions = nullptr;
	rainState.vertexInputAttributeDescriptions = nullptr;
	const auto draw = [&](VansGraphicsShader& shader, std::uint32_t token,
		std::uint32_t vertices, std::uint32_t instances)
	{
		auto* pipeline = commandBuffer.EnsureGraphicsShader(shader, rainState, m_Layouts);
		if (!pipeline) return false;
		commandBuffer.BindGraphicsPipeline(*pipeline);
		commandBuffer.BindDescriptorSets(VK_PIPELINE_BIND_POINT_GRAPHICS, *pipeline, 0, m_Sets, {});
        const std::array<std::uint32_t,6> push{token,sourceMode,static_cast<std::uint32_t>(region.offset.x),
            static_cast<std::uint32_t>(region.offset.y),region.extent.width,region.extent.height};
        commandBuffer.UpdatePushConstants(*pipeline,VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT,
            0u,sizeof(push),push.data());
		commandBuffer.Draw(vertices, instances, 0u, 0u);
		return true;
	};
    return (sourceMode!=VANS_TRANSPARENCY_RAIN_SOURCE_CACHE || draw(*m_StreakSourceShader,firstToken,DoubleConeSegments*6u,1u)) &&
        draw(*m_SplashSourceShader,firstToken+StreakPrimitiveCount,6u,MaximumSplashCount);
}
}
