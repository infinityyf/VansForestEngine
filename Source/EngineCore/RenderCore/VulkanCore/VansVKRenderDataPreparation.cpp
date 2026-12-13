#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "VansVKDevice.h"
#include "VansVKDescriptorManager.h"
#include "VansDescriptorSetLayouts.h"
#include "VansRenderPass.h"
#include "VansMesh.h"
#include "VansShader.h"
#include "../VansShaderManager.h"
#include "../VansScene.h"
#include "../VansCamera.h"
#include "../VansRenderBootstrapSettings.h"
#include "../../Util/VansLog.h"
#include "../../PostProcessCore/VansPostProcessProfile.h"
#include <cmath>
#include <algorithm>
#include <array>
#include <vector>
#include <cstdint>
#include <unordered_set>
#include <stdexcept>

namespace VansGraphics
{
	void VansVKDevice::PrepareInstanceTransformData()
	{
		std::vector<VansRenderNode*> allRenderNodes =
			m_Scene->CollectSSBOManagedRenderNodes();

		VkPhysicalDeviceProperties properties{};
		vkGetPhysicalDeviceProperties(m_VansVKPhysicalDevice, &properties);
		const VkDeviceSize limitBytes = (std::min)(
			static_cast<VkDeviceSize>(properties.limits.maxStorageBufferRange),
			static_cast<VkDeviceSize>(properties.limits.maxTexelBufferElements) * sizeof(float));
		const auto deviceSlotLimit = static_cast<uint32_t>(limitBytes / sizeof(ModelDataStruct));
		const auto requiredSlots = (std::max)(allRenderNodes.size(),
			static_cast<size_t>(TransformSlotAllocator::DEFAULT_CAPACITY));
		if (requiredSlots > deviceSlotLimit)
			throw std::runtime_error("Scene transform capacity exceeds the Vulkan device limit: required=" +
				std::to_string(requiredSlots) + ", limit=" + std::to_string(deviceSlotLimit));

		constexpr uint32_t slotBlockSize = 1024;
		const auto roundedSlots = (static_cast<uint32_t>(requiredSlots) + slotBlockSize - 1) / slotBlockSize * slotBlockSize;
		const auto maxCapacity = (std::min)(roundedSlots, deviceSlotLimit);
		const VkDeviceSize bufferSize = static_cast<VkDeviceSize>(maxCapacity) * sizeof(ModelDataStruct);

		if (!m_Scene->CreateInstanceTransformBuffer(
			m_VansVKLogicDevice,
			bufferSize,
			VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT,
			VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT))
			throw std::runtime_error("Failed to create per-slot instance-transform buffers");

		for (auto* node : allRenderNodes)
		{
			uint32_t slot = m_Scene->AllocateTransformSlot();
			if (slot == TransformSlotAllocator::INVALID_SLOT)
				throw std::runtime_error("Initial scene transform slot allocation failed");

			node->BeforeDrawCall();
			node->SetTransformSlot(static_cast<int>(slot));

			if (!m_Scene->SetInstanceTransformData(node->m_ModelData, slot))
				throw std::runtime_error("Failed to initialize per-slot instance-transform data");
		}

		// ── Step 2.5: m_InstanceTransformData CPU 镜像不再写入 ────────────────

		// ── Step 3: 持久映射 ─────────────────────────────────────────────────
		if (!m_Scene->PersistentlyMapInstanceTransformBuffer())
			throw std::runtime_error("Failed to map per-slot instance-transform buffers");

		VkDescriptorSetLayoutBinding instanceTransformBufferBinding =
		{
			PassBinding::BUFFER_0,
			VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
			1,
			VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
			nullptr
		};
		m_Scene->CreateGlobalTransformDescriptorSet(instanceTransformBufferBinding);
		VANS_LOG("[TransformSlots] loaded=" << allRenderNodes.size()
			<< " capacity=" << maxCapacity << " bytesPerFrame=" << bufferSize);
	}

	void VansVKDevice::PrepareSSGIRenderData()
	{
        if(!m_SSGI.shader)
        {
            m_SSGI.Initialize(*this, m_MaintenanceGraphicsCommandBuffer,
                m_Scene->GetGISettings(), m_RenderWidth, m_RenderHeight);
            // Initialize supplies mode-owned parameters; complete fixed-world bounds from the
            // published GI layout after a resolution rebuild as well as initial scene preparation.
            UploadSSGIParams(m_Scene->GetGISettings());
        }
		const uint32_t tileSize = VansGIReceiverVisibility::ScreenTileSize;
		if (!m_GIReceiverVisibility.WriteBuffer().GetNativeBuffer())
			m_GIReceiverVisibility.Initialize(*this, m_MaintenanceGraphicsCommandBuffer,
			(m_RenderWidth + tileSize - 1u) / tileSize, (m_RenderHeight + tileSize - 1u) / tileSize);
	}

	void VansVKDevice::PrepareResolutionDependentRenderingData(VansRenderPassManager& passes)
	{
		m_GTAO.Initialize(GetPhysicalDevice(), GetDeviceFeatures().shaderStorageImageExtendedFormats,
			m_MaintenanceGraphicsCommandBuffer, { m_RenderWidth, m_RenderHeight });
		m_GTAO.BindGBufferAtIdle(passes);
        // 场景尚未选择时不猜测 GI 模式；加载绑定后只初始化被选中的屏幕路径。
        if(m_Scene->IsSceneReady())PrepareSSGIRenderData();
		m_HZB.Initialize(m_MaintenanceGraphicsCommandBuffer, { m_RenderWidth, m_RenderHeight }, passes);
		m_ScreenSpaceShadow.Initialize(m_VansVKLogicDevice, m_MaintenanceGraphicsCommandBuffer,
			{ m_RenderWidth, m_RenderHeight }, passes, *m_HZB.SceneDepth(),
			m_Scene->GetScreenSpacePunctualShadowSettings());
		m_SSR.Initialize(m_VansVKLogicDevice, m_VansVKGraphicsQueue, m_MaintenanceGraphicsCommandBuffer,
			{ m_RenderWidth, m_RenderHeight }, passes, m_HZB.SceneDepth());
		m_TileLightLists.Initialize(m_VansVKLogicDevice, { m_RenderWidth, m_RenderHeight });
		PublishGlobalTileLightDescriptors(*m_Scene);
		PreparePostProcessRenderData();
	}

	void VansVKDevice::PublishGlobalTileLightDescriptors(VansScene& scene)
	{
		const auto& globalSets = scene.GetGlobalDescriptorSets();
		for (std::uint32_t slot = 0; slot < globalSets.size(); ++slot)
		{
			const auto lists = m_TileLightLists.GetReadBindings(slot);
			scene.WriteGlobalTileLightDescriptors(slot, lists.header, lists.indices);
		}
	}

	void VansVKDevice::PrepareRenderingData()
	{
		m_SceneRenderResourcesPrepared.store(false, std::memory_order_release);
		m_SSR.ReleaseAtIdle();
		m_GIReceiverVisibility.Destroy(m_VansVKLogicDevice);
		m_SSGI.Destroy(m_VansVKLogicDevice);
		m_AmbientSkyCache.Destroy(m_VansVKLogicDevice);
		m_ScreenSpaceShadow.ReleaseAtIdle(m_VansVKLogicDevice);
		m_HZB.ReleaseAtIdle();
		m_TileLightLists.ReleaseAtIdle(m_VansVKLogicDevice);
		m_PunctualShadowPreview.ReleaseAtIdle();
		m_Scene->GetRectLightRenderResources().ReleaseAtIdle();
		m_GTAO.ReleaseAtIdle();
		ReleasePostProcessRenderDataAtIdle();

		m_Scene->GetMaterialManager()->PrepareLightingLookupTextures(m_MaintenanceGraphicsCommandBuffer);
		m_Scene->GetRectLightRenderResources().Initialize(m_MaintenanceGraphicsCommandBuffer);
		auto* passes = VansRenderPassManager::GetInstance();
		PrepareResolutionDependentRenderingData(*passes);
		m_TransmissionGlass.BindSharedTargetsAtIdle(*passes, GetSSRResult());
		m_PunctualShadowPreview.Initialize(m_MaintenanceGraphicsCommandBuffer);
#ifdef _DEBUG
		VkDebugUtilsObjectNameInfoEXT nameInfo = {};
		nameInfo.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT;
		nameInfo.objectType = VK_OBJECT_TYPE_IMAGE;

		auto* gtaoRaw = m_GTAO.GetImages().raw;
		auto* ssgiResult = m_SSGI.GetImage(VansVKSSGI::Image::Result);
		auto* ssrResult = m_SSR.Image(VansVKSSR::Target::Radiance);

		if (gtaoRaw)
		{
			nameInfo.objectHandle = reinterpret_cast<uint64_t>(gtaoRaw->GetImage());
			nameInfo.pObjectName = "GTAORaw";
			VansGraphics::vkSetDebugUtilsObjectNameEXT(m_VansVKLogicDevice, &nameInfo);
		}

		if (ssgiResult)
		{
			nameInfo.objectHandle = reinterpret_cast<uint64_t>(ssgiResult->GetImage());
			nameInfo.pObjectName = "SSGIResult";
			VansGraphics::vkSetDebugUtilsObjectNameEXT(m_VansVKLogicDevice, &nameInfo);
		}

		if (ssrResult)
		{
			nameInfo.objectHandle = reinterpret_cast<uint64_t>(ssrResult->GetImage());
			nameInfo.pObjectName = "SSRResult";
			VansGraphics::vkSetDebugUtilsObjectNameEXT(m_VansVKLogicDevice, &nameInfo);
		}

#endif
		m_SceneRenderResourcesPrepared.store(true, std::memory_order_release);
	}

	void VansVKDevice::PrepareIESProfileData()
	{
		VansIESProfileManager& iesMgr = *m_Scene->GetIESProfileManager();
		iesMgr.CreateGPUResources(m_VansVKLogicDevice);
		iesMgr.UploadAllProfiles(this, m_MaintenanceGraphicsCommandBuffer);
	}

	// ============================================================
	// ============================================================
	void VansVKDevice::PreparePostProcessRenderData()
	{
		const auto& profile = m_Scene->GetPostProcessProfile();
		auto& programs = VansShaderManager::Get();
		m_Exposure.Initialize(m_VansVKLogicDevice, m_VansVKGraphicsQueue, m_MaintenanceGraphicsCommandBuffer,
			programs.FindComputeShader("ExposureLuminance"), programs.FindComputeShader("ExposureAdapt"),
			profile.ToExposureAdaptParams(0.0f), {m_RenderWidth,m_RenderHeight});
		m_DepthOfField.Initialize(m_VansVKLogicDevice, m_MaintenanceGraphicsCommandBuffer,
			{ m_RenderWidth, m_RenderHeight }, programs.FindComputeShader("DepthOfField"),
			profile.ToDepthOfFieldParams(m_RenderWidth, m_RenderHeight));

		m_Bloom.Initialize(m_VansVKLogicDevice, m_MaintenanceGraphicsCommandBuffer,
			{ m_RenderWidth, m_RenderHeight }, programs.FindComputeShader("BloomPrefilter"),
			programs.FindComputeShader("BloomDownsample"), programs.FindComputeShader("BloomUpsample"),
			programs.FindComputeShader("BloomShape"), programs.FindComputeShader("BloomStreak"),
			profile.ToBloomParams(), profile.ToBloomShapeParams());

		VansPostProcessParamsGPU ppParams = profile.ToGPUParams();
		const auto reflectionDebugView = m_Scene->GetReflectionProbeSystem()->GetEditorState().debugView;
		ppParams.m_DebugPassthrough = IsReflectionProbeIsolatedDebugView(reflectionDebugView) ?
			ReflectionProbeDebugDisplayMode(reflectionDebugView) : (m_Scene->GetGISettings().probeOnlyDeferredOutput ? 1.0f : 0.0f);

		for (VansVKBuffer& buffer : m_PostProcessParams)
		{
			buffer.CreatVulkanBuffer(
				m_VansVKLogicDevice, sizeof(VansPostProcessParamsGPU), VK_FORMAT_R32_SFLOAT,
				VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
				VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
			buffer.SetBufferData(&ppParams, 0, sizeof(VansPostProcessParamsGPU));
		}
	}

	void VansVKDevice::ReleasePostProcessRenderDataAtIdle()
	{
		m_Exposure.ReleaseAtIdle(m_VansVKLogicDevice);
		m_DepthOfField.ReleaseAtIdle(m_VansVKLogicDevice);
		m_Bloom.ReleaseAtIdle(m_VansVKLogicDevice);
		for (VansVKBuffer& buffer : m_PostProcessParams)
			buffer.DestroyVulkanBuffer(m_VansVKLogicDevice);
	}

    void VansVKDevice::RebuildRayTracingGeometry(const VansRayTracingGeometryEdits& edits)
    {
        // The maintenance transaction has retired all submitted work. Keep the
        // active AS and GI owner intact until every candidate allocation succeeds.
        std::unique_ptr<VansRayTracingGeometry> candidate;
        try
        {
            if(!m_MaintenanceGraphicsCommandBuffer.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT))
                throw std::runtime_error("Failed to begin candidate AS command buffer");
            candidate=m_Scene->PrepareRayTracingGeometry(this,&m_MaintenanceGraphicsCommandBuffer,edits);
            if(!m_MaintenanceGraphicsCommandBuffer.EndCommandBufferRecord() ||
                !VansVKCommandBuffer::SubmitCommands(m_VansVKGraphicsQueue,m_VansVKLogicDevice,
                    {m_MaintenanceGraphicsCommandBuffer.GetVKCommandBuffer()},{},{},m_MaintenanceGraphicsCommandBuffer.m_CommandBufferFinishSubmitFence) ||
                !m_MaintenanceGraphicsCommandBuffer.ResetCommandBuffer(false))
                throw std::runtime_error("Candidate AS command submission failed");
            m_Scene->ReleaseASTempBuffer(this);
            if(!PrepareGIResourceCandidate(m_Scene->GetGISettings(),*candidate,
                    m_Scene->GetMaterialManager()->GetGIVoxelMaterialInputs()))
                throw std::runtime_error(rayTracingContext.GetResourceError());
            m_Scene->PublishRayTracingGeometry(std::move(candidate));
            m_Hair.RefreshLightingAtIdle(m_Scene->GetSkyLighting().DiffuseIrradiance(), rayTracingContext, m_AmbientSkyCache);
            m_Scene->GetReflectionProbeSystem()->ReleaseGILightingBindings();
            m_SSGI.history.Reset();
            m_AmbientSkyCache.Invalidate();
            ResetFeatureDescriptorSets();
            m_Scene->MarkRenderNodeDescriptorSetsDirty();
        }
        catch(...)
        {
            WaitForIdle();
            m_MaintenanceGraphicsCommandBuffer.ResetCommandBuffer(false);
            m_Scene->ReleaseASTempBuffer(this);
            throw;
        }
    }

    bool VansVKDevice::ApplyRayTracingMaterialOverridesAtIdle(const VansRayTracingMaterialOverrides& overrides)
    {
        const auto& geometry = m_Scene->GetRayTracingGeometry();
        const auto affected = std::count_if(overrides.begin(), overrides.end(), [&](const auto& item)
            { return geometry.meshIndices.count(item.first) != 0; });
        if (!affected)
            return true;
        try
        {
            auto candidate = geometry.ProjectMaterialOverrides(overrides);
            const bool changesInstanceFlags = candidate.requiresTopLevelRebuild;
            if (changesInstanceFlags)
            {
                VansRayTracingGeometryEdits edits;
                edits.materialOverrides = overrides;
                RebuildRayTracingGeometry(edits);
            }
            else
            {
                if (!rayTracingContext.ApplyInstanceMaterialsAtIdle(*m_Scene->GetMaterialManager(), geometry, candidate))
                    return false;
                m_Scene->PublishRayTracingMaterialBindings(std::move(candidate));
            }
            VANS_LOG("[RayTracing] Applied renderer materials instances=" << affected
                << " instanceFlagsChanged=" << changesInstanceFlags);
            return true;
        }
        catch (const std::exception& error)
        {
            VANS_LOG_WARN("[RayTracing] Material override preparation failed: " << error.what());
            return false;
        }
    }

    void VansVKDevice::PrepareRayTracingData()
    {
        RebuildRayTracingGeometry();
        PrepareSSGIRenderData();
        PrepareAmbientSkyCacheRenderData();
        ConfigureHairLightingAtIdle(*VansRenderPassManager::GetInstance());
        UploadSSGIParams(m_Scene->GetGISettings());
        m_Scene->ClearGIProbeResourcesDirty();
        m_Scene->ClearGIParametersDirty();
    }

	void VansVKDevice::PrepareAmbientSkyCacheRenderData()
	{
		auto* camera = m_Scene->GetCamera();
		const auto cameraPosition = camera ? glm::vec3(camera->GetPosition()) : glm::vec3(0.0f);
		m_AmbientSkyCache.Initialize(*this, m_MaintenanceGraphicsCommandBuffer,
			m_Scene->GetGISettings().ambientSkyCache, cameraPosition, rayTracingContext.GetGIWorld() != nullptr);
	}

	// ================================================================
	// ================================================================

} // namespace VansGraphics
