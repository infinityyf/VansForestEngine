#include "VansRayTracing.h"
#include "../VansRenderDiagnostics.h"
#include "../VulkanCore/VansFrameSubmitOrchestrator.h"
#include "../VulkanCore/VansGIFrameSubmission.h"
#include "../../../../EngineAssets/Shaders/GI/GIProbeAtlasLayout.h"
#include "../GICore/VansGIProbeGeometryCache.h"
#include "../../RenderCore/VulkanCore/VansMesh.h"
#include "../GICore/VansGIProbeLayout.h"
#include "../GICore/VansSSGIParameters.h"
#include "../VegetationCore/VansVegetationCollection.h"
#include "../../RenderCore/VulkanCore/VansTexture.h"
#include "../../RenderCore/VulkanCore/VansVKDevice.h"
#include "../../RenderCore/VulkanCore/VansVKCommandBuffer.h"
#include "../../RenderCore/VulkanCore/VansVKDescriptorManager.h"
#include "../../RenderCore/VulkanCore/VansDescriptorSetLayouts.h"
#include "../../RenderCore/VulkanCore/VansRenderPass.h"
#include "../../RenderCore/VansScene.h"
#include "../../RenderCore/VansRenderSceneSnapshot.h"
#include "../../RenderCore/VansRenderNode.h"
#include "../../RenderCore//VansMaterial.h"
#include "../../RenderCore/VansShaderManager.h"
#include "../../Util/VansLog.h"
#include "../../Util/VansProfiler.h"
#include "../GICore/VansGIFrameCost.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <cstring>
#include <cassert>

namespace
{
    constexpr int kGIVisibilityOctaRes = GI_VISIBILITY_OCTA_RES;
    constexpr int kGIIrradianceOctaRes = GI_IRRADIANCE_OCTA_RES;

    void ApplyScrollingGrid(VansGraphics::GIResolvedRegion& region, const VansGraphics::VansGIScrollingGrid& grid)
    {
        region.volumeMin = grid.Minimum();
        region.center = region.volumeMin + region.volumeSize * 0.5f;
        region.scrollOffset = grid.RingOffset(); region.blendCenter = grid.Center();
    }

    VansGraphics::VansGIProbeDispatchParameters BuildGIRegionPushConstant(
        const VansGraphics::GIResolvedRegion& region,
        float maxIndirectRadiance,
        float maxProbeRadiance,
        float distanceSharpness,
        float skyTraceMaxDistance)
    {
        VansGraphics::VansGIProbeDispatchParameters constants{};
        constants.dispatchParams = glm::vec4(
            glm::vec3(region.gridDimensions),
            static_cast<float>(region.raysPerProbe));
        constants.gridParams = glm::vec4(glm::vec3(region.probeSpacing), skyTraceMaxDistance);
        constants.traceParams = { region.trace.maxDistance, region.trace.minVoxelSize, region.trace.scatterMinVoxelSize, 0.0f };
        constants.frameParams = glm::vec4(
            0.0f,
            0.0f,
            0.0f,
            0.0f);
        constants.regionParams = glm::vec4(region.center, region.normalBias);
        constants.lightingParams = glm::vec4(
            std::max(maxIndirectRadiance, 0.0f),
            std::max(maxProbeRadiance, 0.0f),
            0.0f, 0.0f);
        constants.visibilityParams = glm::vec4(std::clamp(distanceSharpness, 8.0f, 16.0f), 0.0f, 0.0f, 0.0f);
        return constants;
    }

    uint32_t CeilDivide(uint32_t value, uint32_t divisor)
    {
        divisor = std::max(divisor, 1u);
        return value / divisor + (value % divisor != 0u ? 1u : 0u);
    }

    void DeleteTexture(VansGraphics::VansTexture*& texture)
    {
        delete texture;
        texture = nullptr;
    }


}

namespace
{
    void RequireGIResource(bool success, const char* operation)
    {
        if (!success) throw std::runtime_error(operation);
    }

    using GIPreviewTargets = std::array<std::unique_ptr<VansGraphics::VansTexture>, VansGraphics::GIRTPreviewModeCount>;

    GIPreviewTargets CreateGIPreviewTargets(VansGraphics::VansVKDevice& device,
        VansGraphics::VansVKCommandBuffer& command, glm::uvec2 size)
    {
        GIPreviewTargets targets;
        if (!size.x || !size.y) return targets;
        for (auto& texture : targets)
        {
            texture = std::make_unique<VansGraphics::VansTexture>();
            RequireGIResource(texture->InitTextureWithoutData(command, int(size.x), int(size.y), 1,
                VK_FORMAT_R32G32B32A32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D, false, true, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE),
                "Failed to initialize GI preview texture");
        }
        RequireGIResource(command.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT),
            "Failed to begin GI preview initialization");
        VkClearColorValue clear{};
        for (auto& texture : targets) command.ClearColorImage(texture->GetImage(), VK_IMAGE_LAYOUT_GENERAL, clear);
        VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, {barrier});
        RequireGIResource(command.EndCommandBufferRecord() && VansGraphics::VansVKCommandBuffer::SubmitCommands(
            device.GetGraphicsQueue(), device.GetLogicDevice(), {command.GetVKCommandBuffer()}, {}, {},
            command.m_CommandBufferFinishSubmitFence) && command.ResetCommandBuffer(false),
            "Failed to initialize GI preview images");
        return targets;
    }
}

VansGraphics::VansGIProbeMemory VansGraphics::VansRayTracing::CaptureMemorySnapshot() const
{
    VansGIProbeMemory result;
    result.available = m_State->m_RTResourcesReady;
    result.regionCount = uint32_t(m_State->m_GIRegions.size());
    static_assert(VansGIProbeMemory{}.regions.size() == kGIMaximumRegionCount);
    std::size_t diagnosticIndex = 0;
    const auto addBuffer = [&](VansGIMemoryUsage& usage, const VansVKBuffer& buffer, const std::string& owner)
    {
        buffer.SetAllocationDiagnosticName((owner + "/Buffer/" + std::to_string(diagnosticIndex++)).c_str(), false);
        usage.bufferCapacityBytes += buffer.GetBufferSize();
        usage.bufferAllocationBytes += buffer.GetAllocationSize();
    };
    const auto addTexture = [&](VansGIMemoryUsage& usage, VansTexture* texture, const std::string& owner)
    {
        if (texture)
        {
            texture->GetImage().SetAllocationDiagnosticName((owner + "/Image/" + std::to_string(diagnosticIndex++)).c_str(), false);
            usage.imageAllocationBytes += texture->GetImage().GetAllocationSize();
        }
    };
    for (uint32_t i = 0; i < result.regionCount; ++i)
    {
        const auto& region = m_State->m_GIRegions[i];
        auto& memory = result.regions[i];
        memory.stableId = region.resolved.stableId;
        memory.physicalProbes = m_State->settings.mode==VansGIMode::FixedWorldDDGI?
            uint32_t(region.probeStateBuffer.GetBufferSize()/48u):region.physicalProbeCount;
        memory.storageDimensions = region.storageDimensions;
        memory.raysPerProbe = region.resolved.raysPerProbe;
        memory.rayCapacity = region.workCapacity*region.directionStride;
        for (const auto* buffer : { &region.geometryIdentities, &region.geometryHitCache, &region.geometryMaterialCache, &region.geometryScatterCache,
            &region.lightingWorkMetadata,
            &region.probeStateBuffer, &region.samplingProbeStateBuffer, &region.previousProbeStateBuffer,
            &region.workBuffer, &region.feedbackBuffer, &region.queueControl })
            addBuffer(memory.storage, *buffer, "GI/Region/" + std::to_string(i));
        for (auto* texture : { region.rayTracingResult, region.irradianceAtlas, region.radianceAtlas, region.visibilityAtlas })
            addTexture(memory.storage, texture, "GI/Region/" + std::to_string(i));
    }
    if (m_State->world) result.world = m_State->world->GetMemoryUsage();
    for (const auto* buffer : { &m_State->m_ProbeTopologyBuffer, &m_State->m_ProbeLayoutBuffer, &m_State->m_SamplingProbeLayoutBuffer, &m_State->m_ProbeAdmission, &m_State->m_TraceGeometryData,
        &m_State->m_BLASInstanceBuffer, &m_State->m_TLASInstanceMaterialBuffer, &m_State->m_TLASInstanceGIEmissionBuffer })
        addBuffer(result.shared, *buffer, "GI/Shared");
    for(const auto* buffer:{&m_State->m_ProbeScratch.hitPositionResult,&m_State->m_ProbeScratch.hitNormalResult,
        &m_State->m_ProbeScratch.hitAlbedoRoughnessResult,&m_State->m_ProbeScratch.hitEmissionResult,
        &m_State->m_ProbeScratch.hitRadianceBuffer,&m_State->m_ProbeScratch.lightingWorkOrder})
        addBuffer(result.frameScratch, *buffer, "GI/FrameScratch");
    addBuffer(result.frameScratch, m_State->m_QueueAvailability, "GI/FrameScratch");
    addBuffer(result.frameScratch, m_State->m_DemandNodeLevels, "GI/FrameScratch");
    for(const auto* buffer:{&m_State->m_QueueInput,&m_State->m_QueueStorage,&m_State->m_QueueStats})addBuffer(result.shared, *buffer, "GI/Shared");
    addBuffer(result.shared, m_State->m_QueueLightingFeedback, "GI/Shared");
    for(const auto& slot:m_State->m_QueueReadbacks)addBuffer(result.shared, slot.buffer, "GI/Shared");
    addBuffer(result.shared, m_State->m_EmptyGIProbeState, "GI/Shared");
    addTexture(result.shared, m_State->m_EmptyGIIrradiance, "GI/Shared");
    addTexture(result.shared, m_State->m_EmptyGIVisibility, "GI/Shared");
    for (auto* texture : m_State->m_GIRTPreviewTextures) addTexture(result.previews, texture, "GI/Previews");
    return result;
}

void VansGraphics::VansRayTracing::SetFixedWorldLayoutReuse(bool enabled)
{
    if (enabled)
    {
        if (!m_FixedWorldLayoutCache) m_FixedWorldLayoutCache = std::make_shared<VansGIFixedWorldLayoutCache>();
    }
    else
    {
        if (m_FixedWorldLayoutCache) m_FixedWorldLayoutCache->Clear();
        m_FixedWorldLayoutCache.reset();
        m_PendingFixedWorldLayoutInputs.reset();
    }
}

void VansGraphics::VansRayTracing::CleanupSceneResources(VkDevice device)
{
	m_WorkPublication->PublishProbes({});
	std::atomic_store(&m_PublishedGIProbeLayout, std::shared_ptr<const GIProbeLayoutSnapshot>{});
	ReleaseSceneResources(device, true);
    m_MemoryPublication->PublishProbes({}, 0);
	m_ResourceError.clear();
}

void VansGraphics::VansRayTracing::ReleaseSceneResources(VkDevice device, bool releaseSharedPipeline)
{

	auto descMgr = VansVKDescriptorManager::GetInstance();

	// 释放 RT descriptor set 和 layout
	m_State->m_RayTextureReplicas.clear();
	m_State->m_RayTextureTable.reset();
	descMgr->DestroyDescriptorSet(m_State->m_RayTracingDescriptorSets);
	descMgr->ReleaseDescriptorSetLayout(m_State->m_RayTracingSetLayout);

	descMgr->DestroyDescriptorSet(m_State->m_GISamplePositionLightDescriptorSets);
	descMgr->ReleaseDescriptorSetLayout(m_State->m_GISamplePositionLightSetLayout);

	descMgr->DestroyDescriptorSet(m_State->m_GIVisibilityUpdateDescriptorSets);
	descMgr->ReleaseDescriptorSetLayout(m_State->m_GIVisibilityUpdateSetLayout);
	descMgr->DestroyDescriptorSet(m_State->m_GIProbeStateDescriptorSets);
	descMgr->ReleaseDescriptorSetLayout(m_State->m_GIProbeStateSetLayout);

	descMgr->DestroyDescriptorSet(m_State->m_GIRTPreviewDescriptorSets);
	descMgr->ReleaseDescriptorSetLayout(m_State->m_GIRTPreviewSetLayout);

	// 释放 RT 相关 buffer
	m_State->m_TraceGeometryData.DestroyVulkanBuffer(device);
	m_State->m_BLASInstanceBuffer.DestroyVulkanBuffer(device);
	m_State->m_TLASInstanceMaterialBuffer.DestroyVulkanBuffer(device);
	m_State->m_ClothInstanceUpdates.clear();
	m_State->m_ClothLightingChanged = false;
	m_State->m_TLASInstanceGIEmissionBuffer.DestroyVulkanBuffer(device);

    DestroyProbeQueue(device);
	for (GIRegionRuntime& region : m_State->m_GIRegions)
		DestroyRegionRuntime(device, region);
	m_State->m_GIRegions.clear();
	m_State->m_Clipmap = {};

	m_State->m_HasAdaptiveRegions = false;
	for (VansTexture*& previewTexture : m_State->m_GIRTPreviewTextures)
		DeleteTexture(previewTexture);

	m_State->m_RayTracingPointLighting = nullptr;
    m_State->m_ProbeGeometryShader = nullptr;
    m_State->m_GILightingWorkShaders.fill(nullptr);

	m_State->m_GIVisibilityUpdateShader = nullptr;
	m_State->m_GIProbeStateShader = nullptr;

	m_State->m_GIRTPreviewShader = nullptr;
	m_State->m_GIWorldPreviewShader = nullptr;

	// 重置 RT 着色器的 pipeline / SBT，下次 CreateRayTracingResource 将重建
	if (releaseSharedPipeline && m_State->m_VansRayTracingShader)
		m_State->m_VansRayTracingShader->TriggerReCreateRayTracingPipeline();
	m_State->m_VansRayTracingShader = nullptr;
    if (releaseSharedPipeline && m_State->m_ReceiverVisibilityShader)
        m_State->m_ReceiverVisibilityShader->TriggerReCreateRayTracingPipeline();
    m_State->m_ReceiverVisibilityShader = nullptr;
    if (releaseSharedPipeline && m_State->m_ReceiverBiasShader)
        m_State->m_ReceiverBiasShader->TriggerReCreateRayTracingPipeline();
    m_State->m_ReceiverBiasShader = nullptr;


	// 标记脏以便下次 CreateRayTracingResource 重新绑定
	m_State->m_GIRTPreviewDescriptorSetIsDirty = true;
	m_State->m_GIRTPreviewRequestFrames = 0;
	m_State->m_ProbeLayoutBuffer.DestroyVulkanBuffer(device);
    m_State->m_SamplingProbeLayoutBuffer.DestroyVulkanBuffer(device);
    m_State->m_ProbeTopologyBuffer.DestroyVulkanBuffer(device);
    m_State->m_DependencyDataOffset=0;m_State->m_DependencyDataWords=0;
    m_State->m_ProbeAdmission.DestroyVulkanBuffer(device);
    for(auto* buffer:{&m_State->m_ProbeScratch.hitPositionResult,&m_State->m_ProbeScratch.hitNormalResult,
        &m_State->m_ProbeScratch.hitAlbedoRoughnessResult,&m_State->m_ProbeScratch.hitEmissionResult,
        &m_State->m_ProbeScratch.hitRadianceBuffer,&m_State->m_ProbeScratch.lightingWorkOrder})
        buffer->DestroyVulkanBuffer(device);
    m_State->m_EmptyGIProbeState.DestroyVulkanBuffer(device);
    DeleteTexture(m_State->m_EmptyGIIrradiance);
    DeleteTexture(m_State->m_EmptyGIVisibility);
	m_State->m_ProbeLayout = {};
	m_State->m_PendingLayoutRegionData.clear();
    m_State->m_PendingScrollData.clear(); m_State->m_ScrollDataOffset = 0;
	m_State->m_RTResourcesReady = false;
    m_State->m_GIRecordingFence = VK_NULL_HANDLE;m_State->m_GIRecordingOwner = 0;
    m_State->m_RecordedGIFrameWork = {};m_State->m_GIFrameWorkComplete = false;
    m_State->world.reset();
    m_State->hasHardwareGeometry = false;

	VANS_LOG("[VansRayTracing] Scene RT resources cleaned up");
}

void VansGraphics::VansRayTracing::DestroyRegionRuntime(VkDevice device, GIRegionRuntime& region)
{
    region.geometryIdentities.DestroyVulkanBuffer(device);
    region.geometryHitCache.DestroyVulkanBuffer(device);
    region.geometryMaterialCache.DestroyVulkanBuffer(device);
    region.geometryScatterCache.DestroyVulkanBuffer(device);
    region.lightingWorkMetadata.DestroyVulkanBuffer(device);
	region.probeStateBuffer.DestroyVulkanBuffer(device);
    region.samplingProbeStateBuffer.DestroyVulkanBuffer(device);
    region.previousProbeStateBuffer.DestroyVulkanBuffer(device);
	region.workBuffer.DestroyVulkanBuffer(device);
    region.feedbackBuffer.DestroyVulkanBuffer(device);
    region.queueControl.DestroyVulkanBuffer(device);
	DeleteTexture(region.rayTracingResult);
	DeleteTexture(region.irradianceAtlas);
    DeleteTexture(region.radianceAtlas);
	DeleteTexture(region.visibilityAtlas);
	region = GIRegionRuntime{};
}

VansGraphics::VansTexture* VansGraphics::VansRayTracing::GetGIRegionIrradianceAtlas(uint32_t regionIndex) const
{
	return regionIndex < m_State->m_GIRegions.size() ? m_State->m_GIRegions[regionIndex].irradianceAtlas : nullptr;
}



VansGraphics::VansTexture* VansGraphics::VansRayTracing::GetGIRegionVisibilityAtlas(uint32_t regionIndex) const
{
	return regionIndex < m_State->m_GIRegions.size() ? m_State->m_GIRegions[regionIndex].visibilityAtlas : nullptr;
}

const VansGraphics::VansVKBuffer* VansGraphics::VansRayTracing::GetGIRegionProbeStateBuffer(uint32_t regionIndex) const
{
    return regionIndex < m_State->m_GIRegions.size() ? &m_State->m_GIRegions[regionIndex].samplingProbeStateBuffer : nullptr;
}

const VansGraphics::VansVKBuffer* VansGraphics::VansRayTracing::GetGIRegionWorkingProbeStateBuffer(uint32_t regionIndex) const
{
	return regionIndex < m_State->m_GIRegions.size() ? &m_State->m_GIRegions[regionIndex].probeStateBuffer : nullptr;
}

VansGraphics::VansTexture* VansGraphics::VansRayTracing::GetGIRegionRadianceAtlas(uint32_t regionIndex) const
{
    return regionIndex < m_State->m_GIRegions.size() ? m_State->m_GIRegions[regionIndex].radianceAtlas : nullptr;
}

const VansGraphics::VansRayTracing::GIRegionRuntime* VansGraphics::VansRayTracing::GetPreviewRegion(
    const VansGISettings& settings) const
{
    if(settings.mode==VansGIMode::FixedWorldDDGI)
        return m_State->m_GIRegions.empty()?nullptr:&m_State->m_GIRegions.front();
    const auto stableId = GetSelectedGIRegionDesc(settings).stableId;
    const auto found = std::find_if(m_State->m_GIRegions.begin(), m_State->m_GIRegions.end(),
        [stableId](const auto& region) { return region.resolved.stableId == stableId; });
    return found == m_State->m_GIRegions.end() ? nullptr : &*found;
}

std::vector<VkDescriptorBufferInfo> VansGraphics::VansRayTracing::ProbeLayoutDescriptors(const VansVKBuffer& state) const
{
    const auto& topology=m_State->m_ProbeTopologyBuffer;
    return {{state.GetNativeBuffer(),0,state.GetBufferSize()},
        {topology.GetNativeBuffer(),0,topology.GetBufferSize()}};
}

std::optional<VansGraphics::VansGIConsumerDescriptors>
VansGraphics::VansRayTracing::BuildGIConsumerDescriptors() const
{
    if (m_State->m_SamplingProbeLayoutBuffer.GetNativeBuffer() == VK_NULL_HANDLE ||
        m_State->m_ProbeTopologyBuffer.GetNativeBuffer() == VK_NULL_HANDLE)
        return std::nullopt;
    VansGIConsumerDescriptors result;
    result.layout = ProbeLayoutDescriptors(m_State->m_SamplingProbeLayoutBuffer);
    result.irradiance.reserve(kGIMaximumRegionCount);
    result.radiance.reserve(kGIMaximumRegionCount);
    result.visibility.reserve(kGIMaximumRegionCount);
    result.probeState.reserve(kGIMaximumRegionCount);
    result.previousProbeState.reserve(kGIMaximumRegionCount);
    for (uint32_t slot = 0; slot < kGIMaximumRegionCount; ++slot)
    {
        const uint32_t index = slot < m_State->m_GIRegions.size() ? slot : 0u;
        const bool empty = m_State->m_GIRegions.empty();
        auto* irradiance = empty ? m_State->m_EmptyGIIrradiance : GetGIRegionIrradianceAtlas(index);
        auto* visibility = empty ? m_State->m_EmptyGIVisibility : GetGIRegionVisibilityAtlas(index);
        auto* radiance = empty ? m_State->m_EmptyGIIrradiance : m_State->m_GIRegions[index].radianceAtlas;
        const auto* state = empty ? &m_State->m_EmptyGIProbeState : GetGIRegionProbeStateBuffer(index);
        const auto* previous = empty ? &m_State->m_EmptyGIProbeState : GetGIRegionPreviousProbeStateBuffer(index);
        if (!irradiance || !radiance || !visibility || !state || !previous ||
            state->GetNativeBuffer() == VK_NULL_HANDLE || previous->GetNativeBuffer() == VK_NULL_HANDLE)
            return std::nullopt;
        result.irradiance.push_back({irradiance->GetImage().GetSampler(), irradiance->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL});
        result.radiance.push_back({radiance->GetImage().GetSampler(), radiance->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL});
        result.visibility.push_back({visibility->GetImage().GetSampler(), visibility->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL});
        result.probeState.push_back({state->GetNativeBuffer(), 0, state->GetBufferSize()});
        result.previousProbeState.push_back({previous->GetNativeBuffer(), 0, previous->GetBufferSize()});
        const auto& control=empty?m_State->m_EmptyGIProbeState:m_State->m_GIRegions[index].queueControl;
        result.scheduleControls.push_back({control.GetNativeBuffer(),0,control.GetBufferSize()});
    }
    return result;
}

void VansGraphics::VansRayTracing::InitializeEmptyGIResources(VansVKDevice& device, VansVKCommandBuffer& command)
{
    // 零区域仍须满足 Shader 静态使用的 descriptor 合同，不创建可更新的假探针。
    m_State->m_EmptyGIIrradiance = new VansTexture();
    RequireGIResource(m_State->m_EmptyGIIrradiance->InitTextureWithoutData(command, 1, 1, 1,
        VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_VIEW_TYPE_2D_ARRAY, false, true, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE),
        "Failed to initialize empty GI irradiance");
    m_State->m_EmptyGIVisibility = new VansTexture();
    RequireGIResource(m_State->m_EmptyGIVisibility->InitTextureWithoutData(command, 1, 1, 1,
        VK_FORMAT_R32G32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D_ARRAY, false, true, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE),
        "Failed to initialize empty GI visibility");
    const auto packed = BuildGIProbeLayoutGPUData({}, nullptr);
    const auto& layout=packed.state;
    const VkDeviceSize layoutBytes = layout.size() * sizeof(glm::uvec4);
    RequireGIResource(m_State->m_ProbeLayoutBuffer.CreatVulkanBuffer(device.GetLogicDevice(), layoutBytes,
        VK_FORMAT_R32G32B32A32_UINT, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
        VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT), "Failed to allocate empty GI layout");
    RequireGIResource(m_State->m_SamplingProbeLayoutBuffer.CreatVulkanBuffer(device.GetLogicDevice(), layoutBytes,
        VK_FORMAT_R32G32B32A32_UINT, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
        VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT), "Failed to allocate empty GI sampling layout");
    RequireGIResource(m_State->m_ProbeTopologyBuffer.CreatVulkanBuffer(device.GetLogicDevice(), packed.topology.size()*sizeof(glm::uvec4),
        VK_FORMAT_R32G32B32A32_UINT,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT|
        VK_BUFFER_USAGE_TRANSFER_SRC_BIT,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT),"Failed to allocate empty GI topology");
    RequireGIResource(m_State->m_EmptyGIProbeState.CreatVulkanBuffer(device.GetLogicDevice(), 3u * sizeof(glm::uvec4),
        VK_FORMAT_R32G32B32A32_SFLOAT, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
        VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT), "Failed to allocate empty GI state");
    RequireGIResource(command.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT),
        "Failed to begin empty GI initialization");
    command.UpdateBuffer(m_State->m_ProbeLayoutBuffer.GetNativeBuffer(), 0, layoutBytes, layout.data());
    command.UpdateBuffer(m_State->m_ProbeTopologyBuffer.GetNativeBuffer(),0,
        packed.topology.size()*sizeof(glm::uvec4),packed.topology.data());
    command.FillBuffer(m_State->m_EmptyGIProbeState.GetNativeBuffer(), 0, m_State->m_EmptyGIProbeState.GetBufferSize(), 0u);
    VkClearColorValue clear{};
    command.ClearColorImage(m_State->m_EmptyGIIrradiance->GetImage(), VK_IMAGE_LAYOUT_GENERAL, clear);
    command.ClearColorImage(m_State->m_EmptyGIVisibility->GetImage(), VK_IMAGE_LAYOUT_GENERAL, clear);
    PublishGISamplingState(&device, command);
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, {barrier});
    RequireGIResource(command.EndCommandBufferRecord() && VansVKCommandBuffer::SubmitCommands(
        device.GetGraphicsQueue(), device.GetLogicDevice(), {command.GetVKCommandBuffer()}, {}, {},
        command.m_CommandBufferFinishSubmitFence) && command.ResetCommandBuffer(false),
        "Failed to initialize empty GI resources");
}

bool VansGraphics::VansRayTracing::CreateRayTracingResource(VansVKDevice* device,
    VansVKCommandBuffer* commandBuffer, VansScene* scene, const VansRayTracingGeometry& geometry, const VansGISettings& settings,
    const std::shared_ptr<const VansGIVoxelMaterialInputs>& materials)
{
    if (!device || !commandBuffer || !scene)
    {
        m_ResourceError = "GI resource creation requires a device, command buffer and scene";
        return false;
    }
    try
    {
        const VkDevice logicalDevice = device->GetLogicDevice();
        const bool retainPipeline = m_State->m_RTResourcesReady;
        auto retiredBytes = std::make_shared<uint64_t>(0);
        auto pending = std::shared_ptr<VansRayTracing>(new VansRayTracing(m_MemoryPublication, m_WorkPublication),
            [logicalDevice, retainPipeline, memory = m_MemoryPublication, retiredBytes](VansRayTracing* resources)
            {
                resources->ReleaseSceneResources(logicalDevice, !retainPipeline);
                delete resources;
                memory->Retire(*retiredBytes);
            });
        if (m_WorldLayoutEpoch == UINT64_MAX) throw std::runtime_error("GI layout epoch exhausted");
        pending->m_WorldLayoutEpoch = m_WorldLayoutEpoch + 1;
        pending->m_FixedWorldLayoutCache = m_FixedWorldLayoutCache;
        pending->InitializeSceneResources(device, commandBuffer, scene, geometry, settings, materials);
        std::shared_ptr<const GIProbeLayoutSnapshot> publishedLayout;
        if (pending->IsReady() && pending->UsesSparseGI())
            publishedLayout = pending->m_State->m_ProbeLayout.CapturePositionSnapshot();
        const auto memory = pending->CaptureMemorySnapshot();
        const uint64_t oldAllocationBytes = m_MemoryPublication->Read().probes.ActiveAllocationBytes();
        // 先登记退役记录，再无异常地发布；旧预览可能仍被当前 GUI 帧引用。
        device->EnqueueDeferredDelete([pending]() {});
        m_State.swap(pending->m_State);
        m_WorldLayoutEpoch = pending->m_WorldLayoutEpoch;
        *retiredBytes = oldAllocationBytes;
        m_MemoryPublication->PublishProbes(memory, oldAllocationBytes);
        m_WorkPublication->PublishProbes({});
        std::atomic_store(&m_PublishedGIProbeLayout, std::move(publishedLayout));
        // 候选 GPU 资源和发布数据全部成功后才允许替换单项 CPU 缓存。
        if (m_FixedWorldLayoutCache && pending->m_PendingFixedWorldLayoutInputs)
        {
            uint64_t requestedBytes = 0;
            const bool stored = m_FixedWorldLayoutCache->Publish(
                std::move(*pending->m_PendingFixedWorldLayoutInputs), m_State->m_ProbeLayout, &requestedBytes);
            try
            {
                VANS_LOG("[GILayoutCache] cache=" << (stored ? "stored" :
                    requestedBytes > VansGIFixedWorldLayoutCache::MaximumRetainedBytes ? "overBudget" : "rejected")
                    << " epoch=" << m_WorldLayoutEpoch << " retainedBytes=" << m_FixedWorldLayoutCache->RetainedBytes()
                    << " requestedBytes=" << requestedBytes);
            }
            catch (...) {} // 资源已经提交，诊断输出失败不得伪报事务回滚。
        }
        m_ResourceError.clear();
        return true;
    }
    catch (const std::exception& error)
    {
        m_ResourceError = error.what();
        VANS_LOG_ERROR("[GI] Resource preparation failed; previous resources retained: " << m_ResourceError);
        return false;
    }
}

void VansGraphics::VansRayTracing::InitializeSceneResources(VansVKDevice* device,
    VansVKCommandBuffer* commandBuffer, VansScene* scene, const VansRayTracingGeometry& geometry, const VansGISettings& settings,
    const std::shared_ptr<const VansGIVoxelMaterialInputs>& materials, const GIWorldBakeScope* bakeScope)
{
    m_State->settings = settings;
    NormalizeGISettings(m_State->settings);
    int blasMeshCount = geometry.vertexBindings.size();
    const auto& instanceData=geometry.instanceGeometry;
	const auto& instanceMaterials=geometry.materials;
	const auto instanceGIEmission=geometry.PackEmission();

    m_State->hasHardwareGeometry = device->SupportsRayTracing() && blasMeshCount != 0 && !instanceData.empty();
    if (!device->SupportsRayTracing() || (!m_State->hasHardwareGeometry && !settings.world.enabled))
    {
        VANS_LOG("[GI] Screen-space GI only, no acceleration structures or probe updates");
        m_State->m_RTResourcesReady = false;
        InitializeEmptyGIResources(*device, *commandBuffer);
        return;
    }

    m_State->m_RTResourcesReady = false;

    const VansGISettings& gi = m_State->settings;

    const bool fixedWorld = gi.mode == VansGIMode::FixedWorldDDGI;
    if (fixedWorld && !gi.fixedWorld.IsValid()) throw std::runtime_error("Invalid fixed-world GI settings");
    VansSceneGeometrySnapshot fixedGeometry;
    VansRenderBoundsIndex fixedReceivers;
    GIProbeRegionDesc fixedDescription;
    std::vector<const GIProbeRegionDesc*> activeRegions = BuildActiveGIRegionOrder(gi);
    if (!fixedWorld && activeRegions.empty())
    {
        VANS_LOG("[CreateRayTracingResource] No enabled GI probe regions; using empty GI resources.");
        InitializeEmptyGIResources(*device, *commandBuffer);
        return;
    }
    if (gi.world.enabled)
    {
        m_State->world = std::make_unique<VansGIWorld>();
        m_State->world->Initialize(*device,*scene,gi.world,m_State->hasHardwareGeometry,GI_PROBE_LIGHTING_TEXELS_PER_FRAME,materials,bakeScope);
        VANS_LOG("[GIWorld] enabled bufferCapacityBytes=" << m_State->world->BufferCapacityBytes()
            << " pendingBricks=" << m_State->world->PendingBricks());
    }
    if (fixedWorld)
    {
        std::string error;
        if (!VansSceneGeometrySnapshot::Capture(*scene, *device, fixedGeometry, error))
            throw std::runtime_error("Fixed-world GI geometry capture failed: " + error);
        glm::vec3 minimum(std::numeric_limits<float>::max()), maximum(-std::numeric_limits<float>::max());
        bool hasBounds = false;
        const auto include = [&](glm::vec3 lo, glm::vec3 hi)
        { minimum = glm::min(minimum, lo); maximum = glm::max(maximum, hi); hasBounds = true; };
        for (const auto* triangles : std::array<const std::vector<VansGeometryTriangle>*, 2>{
            &fixedGeometry.opaque.GetTriangles(), &fixedGeometry.transmissionReceivers})
            for (const auto& triangle : *triangles)
                include(glm::min(triangle.a, glm::min(triangle.b, triangle.c)),
                    glm::max(triangle.a, glm::max(triangle.b, triangle.c)));
        for (const auto& receiver : fixedGeometry.dynamicReceivers) include(receiver.minimum, receiver.maximum);
        if (m_State->world)
        {
            if (const auto terrain = m_State->world->TerrainBounds())
                include(terrain->minimum, terrain->maximum);
        }
        else if (auto* terrain = scene->GetTerrainRenderNode(); terrain && terrain->HasWorldBounds())
            include(terrain->GetWorldBounds().aabb.min, terrain->GetWorldBounds().aabb.max);
        if (const auto* vegetation = scene->GetVegetationCollection())
        {
            fixedReceivers = vegetation->BuildTreeReceiverIndex();
            const auto bounds = fixedReceivers.BoundedExtent();
            if (bounds.IsValid()) include(bounds.min, bounds.max);
        }
        if (!hasBounds) { minimum = glm::vec3(0); maximum = glm::vec3(0); }
        const float maximumSpacing = gi.fixedWorld.MaximumProbeSpacing();
        minimum = glm::floor(minimum / maximumSpacing) * maximumSpacing - maximumSpacing;
        maximum = glm::ceil(maximum / maximumSpacing) * maximumSpacing + maximumSpacing;
        fixedDescription.name = "Fixed World DDGI";
        fixedDescription.mode = GIProbeRegionMode::Adaptive;
        fixedDescription.worldOnly = gi.world.enabled;
        fixedDescription.followView = false;
        fixedDescription.probeSpacing = gi.fixedWorld.minProbeSpacing;
        fixedDescription.size = maximum - minimum;
        fixedDescription.center = (minimum + maximum) * 0.5f;
        fixedDescription.trace = gi.fixedWorld.trace;
        fixedDescription.normalBias = gi.fixedWorld.normalBias;
        activeRegions = {&fixedDescription};
        VANS_LOG("[GILayout] Fixed world bounds " << minimum.x << "," << minimum.y << "," << minimum.z
            << ".." << maximum.x << "," << maximum.y << "," << maximum.z);
    }

    m_State->m_GIRegions.clear();
    m_State->m_GIRegions.reserve(activeRegions.size());
    m_State->m_HasAdaptiveRegions = fixedWorld || HasAdaptiveGIRegions(gi);
    m_State->m_MaxComputeGroupsX = device->GetDeviceProperties().limits.maxComputeWorkGroupCount[0];
    m_State->m_ProbeLayout = {};
    if (activeRegions.size() > kGIMaximumRegionCount)
        throw std::runtime_error("GI authoring region count exceeds the shared descriptor capacity");
    std::vector<GIResolvedRegion> resolvedRegions;
    std::vector<VansGIProbeClipmapLevel> clipmapLevels;
    std::vector<uint32_t> clipmapIndices(activeRegions.size(), UINT32_MAX);
    for (const auto* description : activeRegions)
    {
        auto resolved=ResolveGIRegion(*description);
        if (fixedWorld)
        {
            resolved.volumeSize = fixedDescription.size;
            resolved.volumeMin = fixedDescription.center - fixedDescription.size * 0.5f;
            resolved.gridDimensions = glm::uvec3(1);
            resolved.probeCount = 0;
        }
        if (IsAdaptiveGIRegion(resolved) && description->followView)
            throw std::runtime_error("Adaptive GI regions require fixed bounds; Follow View uses a uniform grid");
        if (resolved.scrolling)
        {
            clipmapIndices[resolvedRegions.size()] = static_cast<uint32_t>(clipmapLevels.size());
            clipmapLevels.push_back({resolved.gridDimensions, resolved.probeSpacing, resolved.center});
        }
        if(gi.world.enabled && !m_State->hasHardwareGeometry)resolved.worldOnly=true;
        resolvedRegions.push_back(resolved);
    }
    {
        std::string error;
        if (!m_State->m_Clipmap.Initialize(clipmapLevels, error)) throw std::runtime_error(error);
        for (size_t index = 0; index < resolvedRegions.size(); ++index)
            if (resolvedRegions[index].scrolling)
                ApplyScrollingGrid(resolvedRegions[index], m_State->m_Clipmap.Grid(clipmapIndices[index]));
    }
    if (m_State->m_HasAdaptiveRegions)
    {
        VansSceneGeometrySnapshot geometry;
        std::string error;
        if (fixedWorld) geometry = std::move(fixedGeometry);
        else if (!VansSceneGeometrySnapshot::Capture(*scene, *device, geometry, error))
            throw std::runtime_error("GI geometry capture failed: " + error);
        auto fixedRegions = resolvedRegions;
        for (auto& region : fixedRegions) if (!IsAdaptiveGIRegion(region)) region.enabled = false;
        using Clock = std::chrono::steady_clock;
        const auto milliseconds = [](Clock::time_point start)
        { return std::chrono::duration<double, std::milli>(Clock::now() - start).count(); };
        bool reused = false;
        double compareMs = 0.0;
        const bool cacheEnabled = fixedWorld && m_FixedWorldLayoutCache && !bakeScope;
        if (cacheEnabled)
        {
            auto inputs = std::make_unique<VansGIFixedWorldLayoutInputs>();
            inputs->domain = fixedRegions.front(); inputs->settings = gi.fixedWorld;
            inputs->geometry = std::move(geometry);
            inputs->receivers = fixedReceivers.CaptureBoundedAABBs();
            if (m_State->world) inputs->constraints = m_State->world->CaptureLayoutSnapshot();
            const auto compareStart = Clock::now();
            reused = m_FixedWorldLayoutCache->TryReuse(*inputs, m_WorldLayoutEpoch, m_State->m_ProbeLayout, error);
            compareMs = milliseconds(compareStart);
            if (!reused && !error.empty()) throw std::runtime_error("GI layout cache rebinding failed: " + error);
            m_PendingFixedWorldLayoutInputs = std::move(inputs);
        }
        const auto buildStart = Clock::now();
        const bool built = reused || (fixedWorld ? m_State->m_ProbeLayout.BuildFixedWorld(fixedRegions.front(), gi.fixedWorld,
            cacheEnabled ? m_PendingFixedWorldLayoutInputs->geometry : geometry,
            m_State->world.get(), m_WorldLayoutEpoch, error, &fixedReceivers) : m_State->m_ProbeLayout.Build(
            fixedRegions, gi.placement, geometry, m_State->world.get(), error));
        if (!built)
            throw std::runtime_error("GI sparse layout failed: " + error);
        if (fixedWorld)
            VANS_LOG("[GILayoutCache] cache=" << (!cacheEnabled ? "disabled" : reused ? "hit" : "miss")
                << " epoch=" << m_WorldLayoutEpoch << " retainedBytes="
                << (m_FixedWorldLayoutCache ? m_FixedWorldLayoutCache->RetainedBytes() : 0u)
                << " compareMs=" << compareMs << " buildMs=" << milliseconds(buildStart));
        const auto& stats = m_State->m_ProbeLayout.Stats();
        VANS_LOG("[GILayout] leaves=" << m_State->m_ProbeLayout.Leaves().size() << " nodes=" << m_State->m_ProbeLayout.Nodes().size()
            << " spacing=" << stats.finestSpacing << ".." << stats.coarsestSpacing
            << " constraints=" << stats.constrainedPositions
            << " parentCells=" << stats.parentCells << " parentProbes=" << stats.parentPositions
            << " parentMaxSize=" << (fixedWorld?gi.fixedWorld.MaximumProbeSpacing():gi.placement.parentProbeMaxSize)
            << " coverageSplits=" << stats.coverageSplits);
    }
    {
        std::vector<std::vector<VansGIProbeAtlasResidency::Source>> sources(resolvedRegions.size());
        for(size_t index=0;index<resolvedRegions.size();++index)
        {
            const auto& r=resolvedRegions[index];const bool sparse=IsAdaptiveGIRegion(r);
            const auto count=sparse?m_State->m_ProbeLayout.Regions()[index].metadata.w:uint32_t(r.probeCount);
            float coarse=0.f;
            if(sparse)for(uint32_t id=0;id<count;++id)coarse=std::max(coarse,m_State->m_ProbeLayout.Positions()[m_State->m_ProbeLayout.Regions()[index].metadata.z+id].positionAndSpacing.w);
            sources[index].reserve(count);
            for(uint32_t id=0;id<count;++id)
            {
                if(sparse)
                {
                    const auto p=m_State->m_ProbeLayout.Positions()[m_State->m_ProbeLayout.Regions()[index].metadata.z+id].positionAndSpacing;
                    sources[index].push_back({glm::vec3(p),p.w>=coarse});
                }
                else sources[index].push_back({r.volumeMin,true}); // 小型规则级联保持完整驻留，滚动身份不变。
            }
        }
        std::string error;
        if(!m_State->m_AtlasResidency.Configure(sources,uint64_t(fixedWorld ? gi.fixedWorld.residentPoolMiB : gi.placement.residentAtlasMiB)*1024u*1024u,
            std::min(device->GetDeviceProperties().limits.maxImageArrayLayers,
                uint32_t(device->GetDeviceProperties().limits.maxStorageBufferRange/(VansGIProbeAtlasResidency::ProbesPerPage*GI_PROBE_REFRESH_RAYS*16u))),error,fixedWorld,fixedWorld))throw std::runtime_error(error);
    }
    {
        std::string error;
        std::vector<std::vector<uint32_t>> placedRegions;
        for (uint32_t index = 0; index < resolvedRegions.size(); ++index)
        {
            const auto& resolved = resolvedRegions[index];
            std::vector<uint32_t> placed;
            const bool sparse = IsAdaptiveGIRegion(resolved);
            const uint32_t count = sparse ? m_State->m_ProbeLayout.Regions()[index].metadata.w : uint32_t(resolved.probeCount);
            placed.reserve(count);
            for (uint32_t probe : m_State->m_AtlasResidency.Placed(index))
            {
                if(resolved.worldOnly && !sparse && m_State->world)
                {
                    const auto dims=resolved.gridDimensions;
                    const glm::uvec3 cell(probe%dims.x,(probe/dims.x)%dims.y,probe/(dims.x*dims.y));
                    const auto position=resolved.scrolling ? m_State->m_Clipmap.Grid(clipmapIndices[index]).Position(probe) : resolved.volumeMin+(glm::vec3(cell)+.5f)*resolved.probeSpacing;
                    // 规则地址保持不变；地表下和木质内部的位置不进入更新表，也不发布为空间采样。
                    if(!m_State->world->IsPositionValid(
                        position,(std::min)(.02f,resolved.probeSpacing*.04f)))continue;
                }
                placed.push_back(probe);
            }
            VANS_LOG("[GILayout] Region '" << resolved.name << "' regular=" << resolved.probeCount
                << " physical=" << count << " scheduled=" << placed.size());
            placedRegions.push_back(std::move(placed));
        }
        m_State->m_GIRegions.resize(resolvedRegions.size());
        for(size_t index=0;index<placedRegions.size();++index)
            m_State->m_GIRegions[index].placedProbes=std::move(placedRegions[index]);
    }
    RequireGIResource(m_State->m_ProbeAdmission.CreatVulkanBuffer(device->GetLogicDevice(), 2u*sizeof(glm::uvec4),
        VK_FORMAT_UNDEFINED, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT), "Failed to allocate GI frame admission");
    {
        auto& scratch=m_State->m_ProbeScratch;
        const VkBufferUsageFlags usage=VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        const VkDeviceSize count=GI_PROBE_LIGHTING_TEXELS_PER_FRAME;
        RequireGIResource(scratch.hitPositionResult.CreatVulkanBuffer(device->GetLogicDevice(),count*sizeof(float),
            VK_FORMAT_UNDEFINED,usage,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT),"Failed to allocate GI frame distances");
        for(auto* buffer:{&scratch.hitNormalResult,&scratch.hitAlbedoRoughnessResult,&scratch.hitEmissionResult,
            &scratch.hitRadianceBuffer,&scratch.lightingWorkOrder})
            RequireGIResource(buffer->CreatVulkanBuffer(device->GetLogicDevice(),count*8u,VK_FORMAT_UNDEFINED,
                usage,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT),"Failed to allocate GI frame scratch");
    }
    auto packedLayout = BuildGIProbeLayoutGPUData(resolvedRegions, m_State->m_HasAdaptiveRegions ? &m_State->m_ProbeLayout : nullptr);
    auto& layoutData=packedLayout.state;
    m_State->m_ScrollDataOffset = layoutData[3].w;
    const auto residencyData=m_State->m_AtlasResidency.GPUData();
    m_State->m_ResidencyDataOffset=uint32_t(layoutData.size());m_State->m_ResidencyDataWords=uint32_t(residencyData.size());
    if(fixedWorld)
    {
        m_State->m_DependencyDataOffset=m_State->m_ResidencyDataOffset+residencyData[2].w;
        // 日常采样发布在依赖区前结束，后续主请求标记及首份覆盖提示均留在工作布局。
        m_State->m_DependencyDataWords=m_State->m_ResidencyDataWords-residencyData[2].w;
    }
    layoutData[4].x=m_State->m_ResidencyDataOffset;
    layoutData.insert(layoutData.end(),residencyData.begin(),residencyData.end());
    const VkDeviceSize layoutBytes = layoutData.size() * sizeof(glm::uvec4);
    const VkDeviceSize topologyBytes=packedLayout.topology.size()*sizeof(glm::uvec4);
    RequireGIResource(topologyBytes<=device->GetDeviceProperties().limits.maxStorageBufferRange &&
        m_State->m_ProbeTopologyBuffer.CreatVulkanBuffer(device->GetLogicDevice(),topologyBytes,VK_FORMAT_R32G32B32A32_UINT,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT|VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT),"Failed to allocate GI immutable topology");
    if (layoutBytes > device->GetDeviceProperties().limits.maxStorageBufferRange ||
        !m_State->m_ProbeLayoutBuffer.CreatVulkanBuffer(device->GetLogicDevice(), layoutBytes, VK_FORMAT_R32G32B32A32_UINT,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
        throw std::runtime_error("Failed to publish GI layout buffer");
    RequireGIResource(m_State->m_SamplingProbeLayoutBuffer.CreatVulkanBuffer(device->GetLogicDevice(), layoutBytes,
        VK_FORMAT_R32G32B32A32_UINT, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
        VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT), "Failed to allocate GI sampling layout");
    VANS_LOG("[GIProbeLayoutMemory] topologyBytes=" << topologyBytes << " workingStateBytes=" << layoutBytes
        << " samplingStateBytes=" << layoutBytes << " sharedTopologyCopies=1");

    auto& shaderManager = VansShaderManager::Get();
    m_State->m_VansRayTracingShader = m_State->hasHardwareGeometry ? shaderManager.FindRayTracingShader("RayTracingTest") : nullptr;
    if (m_State->hasHardwareGeometry && !m_State->m_VansRayTracingShader)
    {
        throw std::runtime_error("[CreateRayTracingResource] Managed RayTracingTest shader is unavailable");
    }

    for(size_t regionIndex=0;regionIndex<activeRegions.size();++regionIndex)
    {
        GIRegionRuntime& regionRuntime=m_State->m_GIRegions[regionIndex];
        regionRuntime.resolved=resolvedRegions[regionIndex];
        regionRuntime.clipmapLevel=clipmapIndices[regionIndex];
        regionRuntime.constants = BuildGIRegionPushConstant(
            regionRuntime.resolved,
            gi.maxIndirectRadiance,
            gi.maxProbeRadiance,
            gi.distanceSharpness,
            fixedWorld && gi.world.enabled && !bakeScope ? gi.fixedWorld.skyTraceMaxDistance : 0.0f);

        regionRuntime.physicalProbeCount = IsAdaptiveGIRegion(regionRuntime.resolved)
            ? m_State->m_ProbeLayout.Regions()[regionIndex].metadata.w : uint32_t(regionRuntime.resolved.probeCount);
        regionRuntime.storageDimensions = regionRuntime.resolved.gridDimensions;
        const uint32_t previewProbeCount = fixedWorld ? m_State->m_AtlasResidency.Layers(regionIndex)*
            VansGIProbeAtlasResidency::ProbesPerPage : regionRuntime.physicalProbeCount;
        if (IsAdaptiveGIRegion(regionRuntime.resolved))
        {
            // 三维图像只负责预览和稳定射线散列，真实世界位置从只读布局表取得。
            const uint32_t side = std::max(1u, uint32_t(std::ceil(std::cbrt(double(previewProbeCount)))));
            regionRuntime.storageDimensions = {side, side,
                std::max(1u, CeilDivide(previewProbeCount, side * side))};
            regionRuntime.constants.dispatchParams = glm::vec4(glm::vec3(regionRuntime.storageDimensions),
                float(regionRuntime.resolved.raysPerProbe));
        }
        const glm::uvec3& grid = regionRuntime.storageDimensions;
        const uint64_t probeCount64 = fixedWorld ? uint64_t(m_State->m_AtlasResidency.Layers(regionIndex))*
            VansGIProbeAtlasResidency::ProbesPerPage : regionRuntime.physicalProbeCount;
        // 临时缓存只容纳本帧预算；每个入选 probe 总是完整追踪。
        const uint32_t workCapacity=std::min({regionRuntime.physicalProbeCount,
            gi.placement.maxProbeUpdatesPerFrame,GI_PROBE_LIGHTING_TEXELS_PER_FRAME/regionRuntime.resolved.raysPerProbe});
        regionRuntime.workCapacity=workCapacity;regionRuntime.directionStride=regionRuntime.resolved.raysPerProbe;
        const uint64_t rayCacheEntries64=std::max<uint64_t>(uint64_t(workCapacity)*regionRuntime.directionStride,1u);
        if (!regionRuntime.workBuffer.CreatVulkanBuffer(device->GetLogicDevice(),
            sizeof(GIProbeWorkHeader) + uint64_t(std::max(workCapacity, 1u)) * sizeof(GIProbeWorkEntry), VK_FORMAT_R32_UINT,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
                VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
            throw std::runtime_error("Failed to allocate GI probe work buffer");
        const uint64_t feedbackBytes = uint64_t(std::max(workCapacity, 1u)) * sizeof(GIProbeFeedback);
        if (!regionRuntime.feedbackBuffer.CreatVulkanBuffer(device->GetLogicDevice(), feedbackBytes, VK_FORMAT_R32_UINT,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
            throw std::runtime_error("Failed to allocate GI completion feedback");
        VANS_LOG("[CreateRayTracingResource] GI region '" << regionRuntime.resolved.name
            << "' grid=" << grid.x << "x" << grid.y << "x" << grid.z
            << " spacing=" << regionRuntime.resolved.probeSpacing
            << " probes=" << probeCount64
            << " activeRayEntries=" << rayCacheEntries64
            << " completeRaysPerProbe=" << regionRuntime.resolved.raysPerProbe);

        regionRuntime.rayTracingResult = new VansTexture();
        RequireGIResource(regionRuntime.rayTracingResult->InitTextureWithoutData(
            *commandBuffer,
            grid.x,
            grid.y,
            grid.z,
            VK_FORMAT_R16G16B16A16_SFLOAT,
            VK_IMAGE_VIEW_TYPE_3D,
            false,
            true), "Failed to initialize GI texture");

        const uint32_t atlasLayers=m_State->m_AtlasResidency.Layers(regionIndex);
        const VkDeviceSize residentProbes=VkDeviceSize(atlasLayers)*VansGIProbeAtlasResidency::ProbesPerPage;
        const VkDeviceSize geometryStreamBytes=residentProbes*GI_PROBE_REFRESH_RAYS*16u;
        RequireGIResource(geometryStreamBytes<=device->GetDeviceProperties().limits.maxStorageBufferRange,
            "GI geometry cache exceeds a storage-buffer descriptor range");
        RequireGIResource(regionRuntime.geometryIdentities.CreatVulkanBuffer(device->GetLogicDevice(),
            residentProbes*sizeof(GIProbeGeometryIdentity), VK_FORMAT_UNDEFINED,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT|VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT),
            "Failed to allocate GI geometry cache identity");
        for(auto* buffer:{&regionRuntime.geometryHitCache,&regionRuntime.geometryMaterialCache,&regionRuntime.geometryScatterCache})
            RequireGIResource(buffer->CreatVulkanBuffer(device->GetLogicDevice(),geometryStreamBytes,VK_FORMAT_UNDEFINED,
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT), "Failed to allocate GI geometry cache stream");
        const uint32_t probesPerAtlasRow=VansGIProbeAtlasResidency::PageColumns;
        const uint32_t probesPerAtlasColumn=VansGIProbeAtlasResidency::PageColumns;
        VANS_LOG("[GIAtlas] region='" << regionRuntime.resolved.name << "' logical=" << probeCount64
            << " resident=" << atlasLayers*VansGIProbeAtlasResidency::ProbesPerPage << " layers=" << atlasLayers);
        regionRuntime.irradianceAtlas = new VansTexture();
        RequireGIResource(regionRuntime.irradianceAtlas->InitTextureWithoutData(
            *commandBuffer,
            probesPerAtlasRow * kGIIrradianceOctaRes,
            probesPerAtlasColumn * kGIIrradianceOctaRes,
            atlasLayers,
            VK_FORMAT_R16G16B16A16_SFLOAT,
            VK_IMAGE_VIEW_TYPE_2D_ARRAY,
            false,
            true,
            VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE), "Failed to initialize GI texture");

        regionRuntime.visibilityAtlas = new VansTexture();
        RequireGIResource(regionRuntime.visibilityAtlas->InitTextureWithoutData(
            *commandBuffer,
            probesPerAtlasRow * kGIVisibilityOctaRes,
            probesPerAtlasColumn * kGIVisibilityOctaRes,
            atlasLayers,
            VK_FORMAT_R32G32_SFLOAT,
            VK_IMAGE_VIEW_TYPE_2D_ARRAY,
            false,
            true,
            VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE), "Failed to initialize GI texture");

        regionRuntime.radianceAtlas = new VansTexture();
        RequireGIResource(regionRuntime.radianceAtlas->InitTextureWithoutData(*commandBuffer,
            probesPerAtlasRow * GI_RADIANCE_OCTA_RES, probesPerAtlasColumn * GI_RADIANCE_OCTA_RES,
            atlasLayers, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_VIEW_TYPE_2D_ARRAY, false, true,
            VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE), "Failed to initialize GI directional radiance atlas");

        RequireGIResource(regionRuntime.lightingWorkMetadata.CreatVulkanBuffer(device->GetLogicDevice(),
            VkDeviceSize(GI_LIGHTING_META_WORDS)*sizeof(uint32_t), VK_FORMAT_UNDEFINED,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT), "Failed to allocate GI lighting metadata");
        RequireGIResource(regionRuntime.probeStateBuffer.CreatVulkanBuffer(device->GetLogicDevice(),
            static_cast<VkDeviceSize>(std::max<uint64_t>(probeCount64, 1u)) * 48u,
            VK_FORMAT_R32G32B32A32_SFLOAT,
            VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT), "Failed to allocate GI buffer");
        RequireGIResource(regionRuntime.samplingProbeStateBuffer.CreatVulkanBuffer(device->GetLogicDevice(),
            regionRuntime.probeStateBuffer.GetBufferSize(), VK_FORMAT_R32G32B32A32_SFLOAT,
            VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT), "Failed to allocate GI sampling state");
        RequireGIResource(regionRuntime.previousProbeStateBuffer.CreatVulkanBuffer(device->GetLogicDevice(),
            regionRuntime.probeStateBuffer.GetBufferSize(), VK_FORMAT_R32G32B32A32_SFLOAT,
            VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT), "Failed to allocate GI visibility origin history");
    }

    if (kRenderDiagnostics && !bakeScope && device->GetShaderTarget().debugPreviews)
    {
        const auto* previewRegion = GetPreviewRegion(m_State->settings);
        auto previews = CreateGIPreviewTargets(*device, *commandBuffer,
            previewRegion ? glm::uvec2(previewRegion->storageDimensions) : glm::uvec2(0));
        for (size_t i = 0; i < previews.size(); ++i) m_State->m_GIRTPreviewTextures[i] = previews[i].release();
    }

    if (m_State->hasHardwareGeometry)
    {
    //提前生成pipeline
    CreateRayTraceDescriptorSets(device, blasMeshCount);
    if (!IsBindlessTextureCountSupported(geometry.textureBindings.size()))
        VANS_LOG_ERROR("[RayTracing] Bindless texture heap overflow: requested=" << geometry.textureBindings.size()
            << ", capacity=" << MAX_BINDLESS_TEXTURES << ". Excess descriptors will not be submitted.");
    m_State->m_RayTextureTable = scene->GetMaterialManager()->CreateBindlessTextureTable(geometry.textureBindings);
    m_State->m_RayTextureReplicas.resize(m_State->m_RayTracingDescriptorSets.size());

    //创建instance data的buffer
    RequireGIResource(m_State->m_BLASInstanceBuffer.CreatVulkanBuffer(device->GetLogicDevice(),
        instanceData.size() * sizeof(uint32_t),
        VK_FORMAT_R32_UINT,
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
    ), "Failed to allocate GI buffer");
    RequireGIResource(m_State->m_BLASInstanceBuffer.SetBufferData(instanceData.data(), 0, instanceData.size() * sizeof(uint32_t)), "Failed to upload GI instance data");

    // 主 GI、透明裁剪与接收点净空共享实际 BLAS 属性布局，不假定固定顶点步长。
    struct alignas(16) MeshLayout { glm::uvec4 offsets{0u, ~0u, ~0u, ~0u}; glm::uvec4 formats{0u}; };
    static_assert(sizeof(MeshLayout) == 32);
    std::vector<MeshLayout> meshLayouts(blasMeshCount);
    for (auto* node : scene->GetOpaqueRenderNodes())
    {
        auto* mesh = node ? node->m_Mesh : nullptr;
        const auto resolved=geometry.MeshIndex(node);
        if (!mesh || resolved<0 || resolved>=blasMeshCount) continue;
        const auto index=uint32_t(resolved);
        auto& layout = meshLayouts[index];
        layout.offsets.x = mesh->GetMeshVertexStride();
        layout.formats.y = mesh->GetDrawGeometry().indexType == VK_INDEX_TYPE_UINT16 ? 1u : 0u;
        for (const auto& attribute : mesh->m_VertexInputAttributeDescriptions)
        {
            if (attribute.binding != 0u || attribute.location > 2u) continue;
            bool half = attribute.format == VK_FORMAT_R16G16_SFLOAT || attribute.format == VK_FORMAT_R16G16B16_SFLOAT || attribute.format == VK_FORMAT_R16G16B16A16_SFLOAT;
            bool full = attribute.format == VK_FORMAT_R32G32_SFLOAT || attribute.format == VK_FORMAT_R32G32B32_SFLOAT || attribute.format == VK_FORMAT_R32G32B32A32_SFLOAT;
            if (!half && !full) continue;
            layout.offsets[attribute.location + 1u] = attribute.offset;
            if (full) layout.formats.x |= 1u << attribute.location;
        }
    }
    RequireGIResource(m_State->m_TraceGeometryData.CreatVulkanBuffer(device->GetLogicDevice(),
        meshLayouts.size() * sizeof(MeshLayout), VK_FORMAT_UNDEFINED, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT), "Failed to allocate receiver mesh layouts");
    RequireGIResource(m_State->m_TraceGeometryData.SetBufferData(meshLayouts.data(), 0,
        meshLayouts.size() * sizeof(MeshLayout)), "Failed to upload receiver mesh layouts");

    // 统一上传实例贴图身份与 Alpha Test 阈值。
    if (instanceMaterials.size() != instanceData.size())
        throw std::runtime_error("GI instance material count does not match TLAS instance count");
    RequireGIResource(m_State->m_TLASInstanceMaterialBuffer.CreatVulkanBuffer(device->GetLogicDevice(),
        instanceMaterials.size() * sizeof(GIInstanceMaterialGPU),
        VK_FORMAT_UNDEFINED,
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
    ), "Failed to allocate GI buffer");
    RequireGIResource(m_State->m_TLASInstanceMaterialBuffer.SetBufferData(instanceMaterials.data(), 0, instanceMaterials.size() * sizeof(GIInstanceMaterialGPU)), "Failed to upload GI instance data");
    for (uint32_t i = 0; i < instanceMaterials.size(); ++i)
        if (instanceMaterials[i].clothMaterialIndex != 0xffffffffu)
            m_State->m_ClothInstanceUpdates.push_back({i, instanceMaterials[i]});

	if (geometry.emission.size() != instanceData.size())
	{
		throw std::runtime_error("[CreateRayTracingResource] TLAS GI emissive payload does not match TLAS instance count.");
	}
	RequireGIResource(m_State->m_TLASInstanceGIEmissionBuffer.CreatVulkanBuffer(device->GetLogicDevice(),
		instanceGIEmission.size() * sizeof(glm::vec4),
		VK_FORMAT_R32G32B32A32_SFLOAT,
		VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT,
		VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT), "Failed to allocate GI buffer");
	RequireGIResource(m_State->m_TLASInstanceGIEmissionBuffer.SetBufferData(instanceGIEmission.data(), 0,
		instanceGIEmission.size() * sizeof(glm::vec4)), "Failed to upload GI instance data");

    // 冷启动时部分 probe 尚未完成首次更新；显式清零资源并由发布状态控制读取。
    }

    if (commandBuffer->BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT))
    {
        // 大布局驻留显存；复用既有初始化提交上传，不让像素查询依赖 host 内存。
        InitializeProbeQueue(*device,*commandBuffer);
        commandBuffer->UpdateBuffer(m_State->m_ProbeLayoutBuffer.GetNativeBuffer(), 0u, layoutBytes, layoutData.data());
        commandBuffer->UpdateBuffer(m_State->m_ProbeTopologyBuffer.GetNativeBuffer(),0u,topologyBytes,packedLayout.topology.data());
        commandBuffer->FillBuffer(m_State->m_ProbeScratch.hitRadianceBuffer.GetNativeBuffer(),0,m_State->m_ProbeScratch.hitRadianceBuffer.GetBufferSize(),0u);
        VkClearColorValue clearSH{};
        for (GIRegionRuntime& regionRuntime : m_State->m_GIRegions)
        {
            const GIProbeWorkHeader empty{{0u,regionRuntime.resolved.raysPerProbe,
                uint32_t(&regionRuntime-m_State->m_GIRegions.data()),IsAdaptiveGIRegion(regionRuntime.resolved)?1u:0u},glm::uvec4(0u)};
            commandBuffer->UpdateBuffer(regionRuntime.workBuffer.GetNativeBuffer(),0,sizeof(empty),&empty);
            commandBuffer->FillBuffer(regionRuntime.geometryIdentities.GetNativeBuffer(), 0, regionRuntime.geometryIdentities.GetBufferSize(), 0u);
			commandBuffer->FillBuffer(regionRuntime.probeStateBuffer.GetNativeBuffer(), 0, regionRuntime.probeStateBuffer.GetBufferSize(), 0u);
			commandBuffer->ClearColorImage(regionRuntime.visibilityAtlas->GetImage(), VK_IMAGE_LAYOUT_GENERAL, clearSH, VK_REMAINING_ARRAY_LAYERS);
			commandBuffer->ClearColorImage(regionRuntime.irradianceAtlas->GetImage(), VK_IMAGE_LAYOUT_GENERAL, clearSH, VK_REMAINING_ARRAY_LAYERS);
            commandBuffer->ClearColorImage(regionRuntime.radianceAtlas->GetImage(), VK_IMAGE_LAYOUT_GENERAL, clearSH, VK_REMAINING_ARRAY_LAYERS);
            commandBuffer->ClearColorImage(regionRuntime.rayTracingResult->GetImage(), VK_IMAGE_LAYOUT_GENERAL, clearSH);
        }

        PublishGISamplingState(device, *commandBuffer);

        VkMemoryBarrier transferToShader{};
        transferToShader.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        transferToShader.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        transferToShader.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;

        commandBuffer->PipelineBarrier(
            VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR |
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
            { transferToShader });

        if (!commandBuffer->EndCommandBufferRecord() ||
            !VansVKCommandBuffer::SubmitCommands(
                device->GetGraphicsQueue(),
                device->GetLogicDevice(),
                { commandBuffer->GetVKCommandBuffer() },
                {}, {},
                commandBuffer->m_CommandBufferFinishSubmitFence) ||
            !commandBuffer->ResetCommandBuffer(false))
        {
            throw std::runtime_error("Failed to initialize GI layout and lighting resources");
        }
    }
    else
    {
        throw std::runtime_error("Failed to begin GI resource initialization");
    }

    const std::array<const char*, 3> lightingWorkNames{
        "GILightingHistogram", "GILightingPrefix", "GILightingScatter" };
    for (size_t index = 0; index < lightingWorkNames.size(); ++index)
    {
        m_State->m_GILightingWorkShaders[index] = shaderManager.FindComputeShader(lightingWorkNames[index]);
        if (!m_State->m_GILightingWorkShaders[index])
            throw std::runtime_error(std::string("Managed GI lighting work shader is unavailable: ") + lightingWorkNames[index]);
    }
    m_State->m_ProbeGeometryShader=shaderManager.FindComputeShader("GIProbeGeometry");
    RequireGIResource(m_State->m_ProbeGeometryShader!=nullptr,"Managed GIProbeGeometry shader is unavailable");
    m_State->m_RayTracingPointLighting = shaderManager.FindComputeShader("GIPointLight");
    if (!m_State->m_RayTracingPointLighting)
    {
        throw std::runtime_error("[CreateRayTracingResource] Managed GIPointLight shader is unavailable");
    }


    //创建cs的set
    CreateGIPointLightDescriptorSets(device);

    m_State->m_GIVisibilityUpdateShader = shaderManager.FindComputeShader("GIVisibilityUpdate");
    if (!m_State->m_GIVisibilityUpdateShader)
    {
        throw std::runtime_error("[CreateRayTracingResource] Managed GIVisibilityUpdate shader is unavailable");
    }

    CreateGIVisibilityUpdateDescriptorSets(device);

    m_State->m_GIProbeStateShader = shaderManager.FindComputeShader("GIProbeState");
    if (!m_State->m_GIProbeStateShader)
    {
        throw std::runtime_error("[CreateRayTracingResource] Managed GIProbeState shader is unavailable");
    }
    CreateGIProbeStateDescriptorSets(device);

    if (kRenderDiagnostics && !bakeScope && device->GetShaderTarget().debugPreviews)
    {
        m_State->m_GIRTPreviewShader = shaderManager.FindComputeShader("GIRTPreview");
        m_State->m_GIWorldPreviewShader = shaderManager.FindComputeShader("GIWorldPreview");
        if (!m_State->m_GIRTPreviewShader)
            throw std::runtime_error("[CreateRayTracingResource] One or more managed GI compute shaders are unavailable");
        CreateGIRTPreviewDescriptorSets(device);
    }

    if (m_State->hasHardwareGeometry)
    {
        auto& shader = *m_State->m_VansRayTracingShader;
        const std::vector<VkDescriptorSetLayout> layouts{m_State->m_RayTracingSetLayout};
        if (bakeScope)
        {
            m_OffscreenRayPipeline = shader.CreateRayTracingPipeline(device, layouts);
            RequireGIResource(m_OffscreenRayPipeline != nullptr, "Failed to create offscreen GI ray tracing pipeline");
        }
        else
            RequireGIResource(shader.GetRayTracingPipeline(device, layouts) != nullptr, "Failed to create GI ray tracing pipeline");
    }

    m_State->m_LightingChanges = {};
	m_State->m_GIRTPreviewRequestFrames = 0;
    m_State->m_RTResourcesReady = true;
}

void VansGraphics::VansRayTracing::UpdateGISettings(VansVKDevice* device,
    VansVKCommandBuffer* commandBuffer, const VansGISettings& settings)
{
    VansGISettings gi = settings;
    NormalizeGISettings(gi);
    if (m_State->m_RTResourcesReady && !GISettingsResourceLayoutEquals(m_State->settings, gi))
        throw std::invalid_argument("GI layout changes require resource preparation");

    const std::vector<const GIProbeRegionDesc*> activeRegions = BuildActiveGIRegionOrder(gi);

    const bool fixedWorld = gi.mode == VansGIMode::FixedWorldDDGI;
    const size_t updateCount = fixedWorld ? m_State->m_GIRegions.size() : std::min(m_State->m_GIRegions.size(), activeRegions.size());
    std::vector<GIResolvedRegion> resolved;
    std::vector<VansGIProbeDispatchParameters> constants;
    resolved.reserve(updateCount);
    constants.reserve(updateCount);
    for (size_t regionIndex = 0; regionIndex < updateCount; ++regionIndex)
    {
        const GIRegionRuntime& region = m_State->m_GIRegions[regionIndex];
        resolved.push_back(fixedWorld ? region.resolved : ResolveGIRegion(*activeRegions[regionIndex]));
        if (resolved.back().scrolling)
        {
            ApplyScrollingGrid(resolved.back(), m_State->m_Clipmap.Grid(region.clipmapLevel));
        }
        if(gi.world.enabled && !m_State->hasHardwareGeometry)resolved.back().worldOnly=true;
        auto value = BuildGIRegionPushConstant(
            resolved.back(),
            gi.maxIndirectRadiance,
            gi.maxProbeRadiance,
            gi.distanceSharpness,
            region.constants.gridParams.w);
        value.dispatchParams = glm::vec4(glm::vec3(region.storageDimensions), float(resolved.back().raysPerProbe));
        value.frameParams.x = region.constants.frameParams.x;
        constants.push_back(value);
    }
    const auto* previewRegion = GetPreviewRegion(gi);
    const glm::uvec2 previewSize = previewRegion ? glm::uvec2(previewRegion->storageDimensions) : glm::uvec2(0);
    auto* oldPreview = m_State->m_GIRTPreviewTextures[0];
    const auto oldSize = oldPreview ? oldPreview->GetImage().GetImageCreateInfo().extent : VkExtent3D{};
    const bool resizePreview = m_State->m_GIRTPreviewShader &&
        (previewSize.x != oldSize.width || previewSize.y != oldSize.height);
    GIPreviewTargets newPreviews;
    std::shared_ptr<GIPreviewTargets> retiredPreviews;
    std::shared_ptr<uint64_t> retiredPreviewBytes;
    if (resizePreview)
    {
        if (!device || !commandBuffer) throw std::invalid_argument("GI preview preparation requires the render maintenance context");
        newPreviews = CreateGIPreviewTargets(*device, *commandBuffer, previewSize);
        retiredPreviewBytes = std::make_shared<uint64_t>(0);
        retiredPreviews = std::shared_ptr<GIPreviewTargets>(new GIPreviewTargets(),
            [memory = m_MemoryPublication, retiredPreviewBytes](GIPreviewTargets* textures)
            {
                delete textures;
                memory->Retire(*retiredPreviewBytes);
            });
    }
    // 参数变更在现有命令流中更新区域记录，不能由 host 改写在途查询缓冲。
    QueueLayoutParameters(resolved);
    // 当前 GUI 帧可能仍引用旧预览；按已有帧退役规则保留，不能随选择立即释放。
    if (retiredPreviews) device->EnqueueDeferredDelete([retiredPreviews]() {});
    // 所有可能分配的准备工作完成后再更新运行数据，保留现有光照历史。
    for (size_t index = 0; index < updateCount; ++index)
    {
        if (!GIProbeTraceSettingsEqual(m_State->m_GIRegions[index].resolved.trace, resolved[index].trace))
            QueueProbeGeometryReset(GIQueueCpuTraceSettingsReset,1u << index);
        m_State->m_GIRegions[index].resolved = std::move(resolved[index]);
        m_State->m_GIRegions[index].constants = constants[index];
    }
    if (retiredPreviews)
        for (size_t i = 0; i < newPreviews.size(); ++i)
        {
            (*retiredPreviews)[i].reset(m_State->m_GIRTPreviewTextures[i]);
            m_State->m_GIRTPreviewTextures[i] = newPreviews[i].release();
        }
    if (resizePreview || GetSelectedGIRegionDesc(gi).stableId != GetSelectedGIRegionDesc(m_State->settings).stableId)
    {
        m_State->m_GIRTPreviewDescriptorSetIsDirty = true;
        m_State->m_GIRTPreviewRequestFrames = 0;
    }
    m_State->settings = std::move(gi);
    if (retiredPreviews)
    {
        *retiredPreviewBytes = m_MemoryPublication->Read().probes.previews.AllocationBytes();
        m_MemoryPublication->PublishProbes(CaptureMemorySnapshot(), *retiredPreviewBytes);
    }
    m_ResourceError.clear();
}

void VansGraphics::VansRayTracing::QueueLayoutParameters(const std::vector<GIResolvedRegion>& resolved)
{
    const auto packed = BuildGIProbeLayoutGPUData(resolved, nullptr);
    const auto& records=packed.state;
    const size_t regionEnd = VansGIProbeAtlasResidency::HeaderWords + resolved.size() * 5u;
    std::vector<glm::uvec4> regionRecords(records.begin() + VansGIProbeAtlasResidency::HeaderWords, records.begin() + regionEnd);
    std::vector<glm::uvec4> scrollRecords(records.begin() + regionEnd, records.end());
    if (m_State->m_HasAdaptiveRegions)
        for (size_t index = 0; index < resolved.size(); ++index)
        {
            if (!IsAdaptiveGIRegion(resolved[index])) continue;
            auto region = m_State->m_ProbeLayout.Regions()[index];
            region.volumeSizeAndBias.w = resolved[index].normalBias;
            std::memcpy(regionRecords.data() + index * 5u, &region, sizeof(region));
        }
    m_State->m_PendingLayoutRegionData = std::move(regionRecords);
    m_State->m_PendingScrollData = std::move(scrollRecords);
}

void VansGraphics::VansRayTracing::UpdateAtlasResidency(glm::vec3 center)
{
    if(!m_State->m_AtlasResidency.NeedsMove(center))return;
    if(m_State->m_GIRecordingFence!=VK_NULL_HANDLE)throw std::logic_error("GI atlas residency cannot change during an unresolved recording");
    // 页表为小型 CPU 数据；全部调度资格验证后再发布映射，失败不会改变活动布局。
    auto residency=m_State->m_AtlasResidency;
    auto changes=residency.Move(center);
    if(changes.empty()){m_State->m_AtlasResidency=std::move(residency);return;}
    std::vector<GIProbePlacementUpdate> placements;
    for(const auto& change:changes)
    {
        GIProbePlacementUpdate p;p.region=change.region;p.indices=change.placed;p.recycled=change.cleared;
        const auto& r=m_State->m_GIRegions.at(change.region);
        p.positions.reserve(p.indices.size());
        const auto first=m_State->m_ProbeLayout.Regions()[change.region].metadata.z;
        for(auto id:p.indices)p.positions.push_back(glm::vec3(m_State->m_ProbeLayout.Positions()[first+id].positionAndSpacing));
        placements.push_back(std::move(p));
    }
    auto data=residency.GPUData();std::string error;
    if(!ApplyProbePlacements(std::move(placements),error))throw std::runtime_error(error);
    m_State->m_AtlasResidency=std::move(residency);m_State->m_PendingResidencyData=std::move(data);
    for(auto& change:changes)
    {
        auto& clear=m_State->m_GIRegions[change.region].pendingStateClears;
        if (m_State->m_AtlasResidency.IsFixedWorld())
        {
            for (uint32_t probe : change.cleared)
                if (const uint32_t slot=m_State->m_AtlasResidency.Slot(change.region,probe);
                    slot != VansGIProbeAtlasResidency::Invalid) m_State->m_GIRegions[change.region].pendingSlotClears.push_back(slot);
        }
        else clear.insert(clear.end(),change.cleared.begin(),change.cleared.end());
    }
}

void VansGraphics::VansRayTracing::SetProbeViewPrediction(
    const glm::mat4& viewProjection,glm::vec3 position,glm::vec2 temporalJitterNdc)
{
    if(!std::isfinite(temporalJitterNdc.x) || !std::isfinite(temporalJitterNdc.y))
        throw std::invalid_argument("Nonfinite GI temporal-jitter support guard");
    m_State->m_QueueFrame.viewProjection=viewProjection;
    m_State->m_QueueFrame.viewPosition=glm::vec4(position,1.f);
    m_State->m_QueueFrame.supportViewGuard=glm::vec4(glm::abs(temporalJitterNdc),0.f,0.f);
}

void VansGraphics::VansRayTracing::SetWorldViewCenter(glm::vec3 center)
{
    UpdateAtlasResidency(center);
    m_State->m_QueueFrame.viewPosition=glm::vec4(center,1.f);
    if (!std::any_of(m_State->m_GIRegions.begin(), m_State->m_GIRegions.end(),
        [this, center](const auto& region){return region.resolved.scrolling && center != m_State->m_Clipmap.Grid(region.clipmapLevel).Center();}))
    { if (m_State->world) m_State->world->SetViewCenter(center); return; }
    if (m_State->m_GIRecordingFence != VK_NULL_HANDLE)
        throw std::logic_error("GI scrolling cannot change during an unresolved recording");
    const size_t count = m_State->m_GIRegions.size();
    bool recycled = false;
    std::vector<GIResolvedRegion> resolved; resolved.reserve(count);
    std::vector<std::vector<uint32_t>> entering(count), clears(count);
    auto clipmap = m_State->m_Clipmap;
    std::vector<VansGIProbeClipmapScroll> changes;
    std::string error;
    // 先验证全部级联，再发布；任一坐标失败都不能留下半个已移动场景。
    if (!clipmap.Move(center, changes, error)) throw std::runtime_error(error);
    size_t changeIndex = 0;
    for (size_t index = 0; index < count; ++index)
    {
        const auto& region = m_State->m_GIRegions[index];
        resolved.push_back(region.resolved);
        if (!region.resolved.scrolling) continue;
        if (changeIndex < changes.size() && changes[changeIndex].level == region.clipmapLevel)
            entering[index] = std::move(changes[changeIndex++].entering);
        if (!entering[index].empty()) recycled = true;
        ApplyScrollingGrid(resolved.back(), clipmap.Grid(region.clipmapLevel));
    }
    std::vector<GIProbePlacementUpdate> placements;
    if (recycled)
    {

        for (size_t index = 0; index < count; ++index)
        {
            if (entering[index].empty()) continue;
            const auto& region = m_State->m_GIRegions[index];
            const auto& old = m_State->m_GIRegions[index].placedProbes;
            std::vector<uint32_t> placed; placed.reserve(region.physicalProbeCount);
            size_t oldCursor = 0, newCursor = 0;
            for (uint32_t id = 0; id < region.physicalProbeCount; ++id)
            {
                bool valid = oldCursor < old.size() && old[oldCursor] == id;
                if (valid) ++oldCursor;
                if (newCursor < entering[index].size() && entering[index][newCursor] == id)
                {
                    ++newCursor;
                    valid = !region.resolved.worldOnly || !m_State->world ||
                        m_State->world->IsPositionValid(clipmap.Grid(region.clipmapLevel).Position(id),
                            (std::min)(.02f, resolved[index].probeSpacing * .04f));
                }
                if (valid) placed.push_back(id);
            }
            GIProbePlacementUpdate placement;placement.region=index;placement.indices=std::move(placed);placement.recycled=entering[index];
            placement.positions.reserve(placement.indices.size());
            for(uint32_t id:placement.indices)placement.positions.push_back(clipmap.Grid(region.clipmapLevel).Position(id));
            placements.push_back(std::move(placement));
            clears[index] = region.pendingStateClears;
            clears[index].insert(clears[index].end(), entering[index].begin(), entering[index].end());
        }
    }
    QueueLayoutParameters(resolved);
    if(!ApplyProbePlacements(std::move(placements),error))throw std::runtime_error(error);
    m_State->m_Clipmap = std::move(clipmap);
    for (size_t index = 0; index < count; ++index)
    {
        auto& region = m_State->m_GIRegions[index];
        region.resolved = std::move(resolved[index]);
        region.constants.regionParams = glm::vec4(region.resolved.center, region.resolved.normalBias);
        if (!entering[index].empty())
        { region.pendingStateClears = std::move(clears[index]); }
    }
    if (m_State->world) m_State->world->SetViewCenter(center);
}

void VansGraphics::VansRayTracing::RequestGIRTPreviews(
    uint32_t zSlice,
    uint32_t rayIndex,
    float exposure,
    float positionScale)
{
    std::lock_guard<std::mutex> lock(m_PreviewRequestMutex);
    m_PendingPreviewRequest = GIRTPreviewRequest{zSlice, rayIndex, exposure, positionScale};
}

void VansGraphics::VansRayTracing::ApplyGIRTPreviewRequest(const GIRTPreviewRequest& request)
{
    const auto [zSlice, rayIndex, exposure, positionScale] = request;
    const GIRegionRuntime* previewRegion = GetPreviewRegion(m_State->settings);
    if (!m_State->m_RTResourcesReady || previewRegion == nullptr)
        return;

    const uint32_t zCount = std::max(previewRegion->storageDimensions.z, 1u);
    const uint32_t rayCount = std::max(previewRegion->resolved.raysPerProbe, 1u);
    const uint32_t raysPerActiveProbe = rayCount;
    const uint32_t safeZSlice = zSlice == std::numeric_limits<uint32_t>::max()
        ? std::numeric_limits<uint32_t>::max()
        : std::min(zSlice, zCount - 1u);
    for (uint32_t mode = 0u; mode < GIRTPreviewModeCount; ++mode)
    {
        GIRTPreviewPushConstant& constants = m_State->m_GIRTPreviewConstants[mode];
        constants.gridParams = glm::vec4(
            glm::vec3(previewRegion->storageDimensions),
            static_cast<float>(rayCount));
        constants.selectionParams = glm::vec4(
            static_cast<float>(mode),
            safeZSlice==std::numeric_limits<uint32_t>::max()?-1.f:static_cast<float>(safeZSlice),
            static_cast<float>(std::min(rayIndex, rayCount - 1u)),
            std::max(exposure, 0.001f));
        constants.displayParams = glm::vec4(
			std::max(positionScale, 0.0001f), 0.0f,
			std::max(previewRegion->resolved.trace.maxDistance, 0.001f), 0.0f);
		constants.updateParams = glm::vec4(
			previewRegion->constants.frameParams.x,
			previewRegion->constants.frameParams.y,
			previewRegion->constants.frameParams.z,
			static_cast<float>(raysPerActiveProbe));
    }

    // The editor refreshes this lease while the preview is visible. It avoids
    // paying for the gather pass after the window is closed.
    m_State->m_GIRTPreviewRequestFrames = 3;
}

bool VansGraphics::VansRayTracing::ApplyWorldColorPatch(uint32_t map,uint32_t x,uint32_t y,uint32_t w,uint32_t h,const std::vector<uint8_t>& pixels)
{
    return !m_State->world || m_State->world->ApplyColorPatch(map,x,y,w,h,pixels);
}

bool VansGraphics::VansRayTracing::ApplyWorldHeightPatch(uint32_t x,uint32_t z,uint32_t w,uint32_t h,
    const std::vector<uint8_t>& pixels, bool retainFixedProbeLayout)
{
    if(!m_State->world)return true;
    if(m_State->m_GIRecordingFence!=VK_NULL_HANDLE)return false;
    // 道路作者预览沿用已装配的固定探针位置，按新高度更新追踪数据与探针状态。
    // 正式装配和其他高度更新继续采用几何自适应布局的原有准入规则。
    const bool retainLayout = retainFixedProbeLayout && m_State->m_AtlasResidency.IsFixedWorld();
    if(!retainLayout && m_State->m_HasAdaptiveRegions && std::any_of(m_State->m_GIRegions.begin(),m_State->m_GIRegions.end(),
        [](const auto& region){return region.resolved.worldOnly && IsAdaptiveGIRegion(region.resolved);}))return false;
    GIWorldHeightData::Patch changed;
    if(!m_State->world->ApplyHeightPatch(x,z,w,h,pixels,changed))return false;
    if (retainLayout && changed.heights.empty()) return true;
    m_State->m_PendingQueueCpuEventSourceMask|=GIQueueCpuHeightPatchGeometryReset;
    InvalidateWorldGeometry(GIWorldDirtyRegions({{changed.minimum,changed.maximum}}));
    return true;
}

bool VansGraphics::VansRayTracing::QueueWorldSourceChanges(GIVoxelSourceChanges changes)
{
    if(!m_State->world)return true;
    // 固定目录不随 PCG 驻留变化重建；来源变更沿世界场的脏区事务更新遮挡和已有槽。
    if(m_State->settings.mode!=VansGIMode::FixedWorldDDGI && m_State->m_HasAdaptiveRegions && std::any_of(m_State->m_GIRegions.begin(),m_State->m_GIRegions.end(),
        [](const auto& region){return region.resolved.worldOnly && IsAdaptiveGIRegion(region.resolved);}))return false;
    return m_State->world->QueueSourceChanges(std::move(changes));
}

void VansGraphics::VansRayTracing::InvalidateWorldGeometry(const GIWorldDirtyRegions& changed)
{
    m_State->m_PendingQueueCpuEventSourceMask|=GIQueueCpuWorldGeometryReset;
    if(m_State->m_AtlasResidency.IsGpuManaged()){QueueProbeGeometryReset(GIQueueCpuWorldGeometryReset);return;}
    for(uint32_t index=0;index<m_State->m_GIRegions.size();++index)
    {
        auto& region=m_State->m_GIRegions[index];const auto& resolved=region.resolved;
        if(!resolved.worldOnly)continue;
        const auto& old=m_State->m_GIRegions[index].placedProbes;
        std::vector<uint32_t> placed,reset,clear;placed.reserve(region.physicalProbeCount);
        size_t cursor=0;const auto dims=resolved.gridDimensions;const float spacing=resolved.probeSpacing;
        for(uint32_t probe=0;probe<region.physicalProbeCount;++probe)
        {
            const bool existed=cursor<old.size() && old[cursor]==probe;if(existed)++cursor;
            const glm::uvec3 cell(probe%dims.x,(probe/dims.x)%dims.y,probe/(dims.x*dims.y));
            const auto position=resolved.scrolling ? m_State->m_Clipmap.Grid(region.clipmapLevel).Position(probe) : resolved.volumeMin+(glm::vec3(cell)+.5f)*spacing;
            const bool nearSurface=changed.Intersects({position-glm::vec3(spacing),position+glm::vec3(spacing)});
            const bool valid=nearSurface?m_State->world->IsPositionValid(position,std::min(.02f,spacing*.04f)):existed;
            if(valid)placed.push_back(probe);
            if(valid && changed.Intersects({position,position},resolved.trace.maxDistance))reset.push_back(probe);
            // 新旧几何附近的 relocation 和发布状态一起清除，远处保留已发布历史。
            if(existed!=valid || nearSurface)clear.push_back(probe);
        }
        std::string error;
        if(!ApplyPlacedProbes(index,std::move(placed),reset,error))
            throw std::runtime_error(error);
        region.pendingStateClears.insert(region.pendingStateClears.end(),clear.begin(),clear.end());
    }
}

void VansGraphics::VansRayTracing::InvalidateSceneGeometry(const GIWorldDirtyRegions& changed)
{
    m_State->m_PendingQueueCpuEventSourceMask|=GIQueueCpuSceneGeometryReset;
    if(m_State->m_AtlasResidency.IsGpuManaged()){QueueProbeGeometryReset(GIQueueCpuSceneGeometryReset);return;}
    for(std::uint32_t index=0;index<m_State->m_GIRegions.size();++index)
    {
        const auto& region=m_State->m_GIRegions[index];const auto& resolved=region.resolved;
        if(resolved.worldOnly) continue;
        for(auto probe:region.placedProbes)
        {
            glm::vec3 position;float spacing=resolved.probeSpacing;
            if(resolved.scrolling) position=m_State->m_Clipmap.Grid(region.clipmapLevel).Position(probe);
            else if(IsAdaptiveGIRegion(resolved))
            {
                const auto first=m_State->m_ProbeLayout.Regions()[index].metadata.z;
                const auto placed=m_State->m_ProbeLayout.Positions()[first+probe].positionAndSpacing;
                position=glm::vec3(placed);spacing=placed.w;
            }
            else
            {
                const auto dims=resolved.gridDimensions;
                const glm::uvec3 cell(probe%dims.x,(probe/dims.x)%dims.y,probe/(dims.x*dims.y));
                position=resolved.volumeMin+(glm::vec3(cell)+.5f)*spacing;
            }
            if(changed.Intersects({position,position},resolved.trace.maxDistance+spacing))
                m_State->m_QueueEvents.push_back({index,probe,GIQueueDirtyGeometry,0});
        }
    }
}

void VansGraphics::VansRayTracing::PrepareWorldUpdates()
{
    VANS_CPU_SCOPE(GIProfileScope(GICostStage::WorldPublish));
    if(m_State->m_GIRecordingFence!=VK_NULL_HANDLE)
        throw std::logic_error("World geometry cannot publish during an unresolved GI recording");
    if(m_State->world)
    {
        try
        {
            if(const auto changed=m_State->world->PrepareUpdates())
            {
                m_State->m_PendingQueueCpuEventSourceMask|=GIQueueCpuWorldPreparedSourceDelta;
                if(changed->residencyOnly && m_State->m_AtlasResidency.IsGpuManaged())
                {
                    m_State->m_PendingWorldResidencyRefresh=true;
                    m_State->m_PendingQueueCpuEventSourceMask|=GIQueueCpuWorldResidencyRefresh;
                }
                else InvalidateWorldGeometry(changed->regions);
            }
        }
        catch(...)
        {
            // CPU 索引可能已交换但调度准备尚未完成；不让半次发布成为后续查询基础。
            m_State->world->InvalidateSources();
            throw;
        }
    }
}

void VansGraphics::VansRayTracing::RecordWorldProbeInvalidation(VansVKCommandBuffer& command)
{
    for(size_t regionIndex=0;regionIndex<m_State->m_GIRegions.size();++regionIndex)
    {
        auto& region=m_State->m_GIRegions[regionIndex];
        auto& cleared=region.pendingStateClears;
        auto& recorded=m_State->m_RecordedQueueRequests.stateClears.at(regionIndex);
        if(!recorded.empty())throw std::logic_error("GI probe invalidation was recorded twice before submission resolution");
        if(m_State->m_AtlasResidency.IsFixedWorld())
        {
            for(uint32_t probe:cleared)
                if(const uint32_t slot=m_State->m_AtlasResidency.Slot(regionIndex,probe);
                    slot!=VansGIProbeAtlasResidency::Invalid)region.pendingSlotClears.push_back(slot);
            cleared=std::move(region.pendingSlotClears);region.pendingSlotClears.clear();
        }
        if(cleared.empty())continue;
        std::sort(cleared.begin(),cleared.end());cleared.erase(std::unique(cleared.begin(),cleared.end()),cleared.end());
        VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        barrier.srcAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
        command.PipelineBarrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,{barrier});
        for(size_t begin=0;begin<cleared.size();)
        {
            size_t end=begin+1;while(end<cleared.size() && cleared[end]==cleared[end-1]+1)++end;
            const VkDeviceSize offset=VkDeviceSize(cleared[begin])*48,bytes=VkDeviceSize(end-begin)*48;
            command.FillBuffer(region.probeStateBuffer.GetNativeBuffer(),offset,bytes,0);
            // 历史也只清除回收槽位；即使本帧以相同追踪偏移重新发布，接收端也不能复用旧身份。
            command.FillBuffer(region.previousProbeStateBuffer.GetNativeBuffer(),offset,bytes,0);begin=end;
        }
        barrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;barrier.dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_TRANSFER_READ_BIT;
        command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,{barrier});
        // 不让已录制请求在后续帧重复清空历史；提交结果仍由既有事务确认。
        if (m_State->m_GIRecordingFence)
            recorded.swap(cleared);
        else
            cleared.clear();
    }
}

void VansGraphics::VansRayTracing::MarkGIQueueGlobalLighting(uint32_t source)
{
    const uint32_t stamp=m_State->m_QueueSerial+1u;
    if(m_State->m_QueueGlobalLighting!=stamp)m_State->m_QueueGlobalLightingSourceMask=0u;
    m_State->m_QueueGlobalLighting=stamp;m_State->m_LastLightingInputFrame=stamp;
    m_State->m_QueueGlobalLightingSourceMask|=source;
    m_State->m_PendingQueueCpuEventSourceMask|=source;
}

void VansGraphics::VansRayTracing::InvalidateLocalLighting(const VansGILightingBounds& bounds, float changeAmount, bool worldOnly)
{
    const uint32_t source=worldOnly?GIQueueCpuWorldMaterialLighting:GIQueueCpuLocalLighting;
    m_State->m_PendingQueueCpuEventSourceMask|=source;
    if(m_State->m_AtlasResidency.IsGpuManaged())
    {MarkGIQueueGlobalLighting(source);return;}
    for (size_t index = 0; index < m_State->m_GIRegions.size(); ++index)
    {
        const auto& region = m_State->m_GIRegions[index];
        const auto& resolved = region.resolved;
        if (worldOnly && !resolved.worldOnly) continue;
        std::vector<uint32_t> dirty;
        for (auto probe : m_State->m_GIRegions[index].placedProbes)
        {
            glm::vec3 position;
            float spacing = resolved.probeSpacing;
            if (resolved.scrolling) position = m_State->m_Clipmap.Grid(region.clipmapLevel).Position(probe);
            else if (IsAdaptiveGIRegion(resolved))
            {
                const auto first = m_State->m_ProbeLayout.Regions()[index].metadata.z;
                const auto placed = m_State->m_ProbeLayout.Positions()[first + probe].positionAndSpacing;
                position = glm::vec3(placed);
                spacing = placed.w;
            }
            else
            {
                const auto dims = resolved.gridDimensions;
                const glm::uvec3 cell(probe % dims.x, (probe / dims.x) % dims.y, probe / (dims.x * dims.y));
                position = resolved.volumeMin + (glm::vec3(cell) + .5f) * spacing;
            }
            // probe 可在射程内任意表面采到灯光；额外 spacing 覆盖 relocation。
            if (bounds.IntersectsProbe(position, resolved.trace.maxDistance + spacing)) dirty.push_back(probe);
        }
        std::string error;
        if (!dirty.empty())
        {
            if(changeAmount>0.f)
                for(uint32_t probe:dirty)m_State->m_QueueEvents.push_back({uint32_t(index),probe,GIQueueDirtyLighting,0});
            m_State->m_LastLightingInputFrame=m_State->m_QueueSerial+1u;
            // 世界材质发布同时改变缓存中的命中反照率，需要重新追踪。
            if(worldOnly && !ApplyPlacedProbes(index,
                m_State->m_GIRegions[index].placedProbes,dirty,error))throw std::runtime_error(error);
        }
    }
}

void VansGraphics::VansRayTracing::AcceptGIProbeUpdate(uint64_t ownerRenderFrameSerial)
{
    if (m_State->m_GIRecordingFence == VK_NULL_HANDLE ||
        m_State->m_GIRecordingOwner != ownerRenderFrameSerial ||
        !m_State->m_GIFrameWorkComplete)
        return;

    auto& slot = m_State->m_QueueReadbacks.at(m_State->m_QueueSlot);
    slot.work = m_State->m_RecordedGIFrameWork;
    slot.work.available = true;
    m_State->m_AcceptedProbeLightingSlot = m_State->m_AcceptedProbeLightingSlot == 1u ? 2u : 1u;
    // 成功提交后消费本次事件与状态清理；取消路径会恢复尚未确认的请求。
    m_State->m_RecordedQueueRequests = {};
    m_State->m_GIFrameWorkComplete = false;
    m_State->m_GIRecordingFence = VK_NULL_HANDLE;
    m_State->m_GIRecordingOwner = 0;
}

void VansGraphics::VansRayTracing::CompleteGIProbeUpdate(VkFence completionFence)
{
    if(completionFence==VK_NULL_HANDLE)return;
    // 同步维护录制由调用者确认 fence 完成，普通渲染已在提交成功时确认。
    if(completionFence == m_State->m_GIRecordingFence)
    {
        AcceptGIProbeUpdate(m_State->m_GIRecordingOwner);
        if(m_State->m_GIRecordingFence != VK_NULL_HANDLE)
            DiscardGIProbeUpdate(m_State->m_GIRecordingOwner);
    }
    const auto it = std::find_if(m_State->m_QueueReadbacks.begin(),m_State->m_QueueReadbacks.end(),
        [completionFence](const auto& slot){ return slot.fence == completionFence; });
    if(it != m_State->m_QueueReadbacks.end() && it->work.available)
    {
        auto& slot = *it;
        slot.buffer.InvalidateMappedRange(0,sizeof(GIProbeQueueStats));
        GIProbeQueueStats stats;std::memcpy(&stats,slot.buffer.GetMappedPtr(),sizeof(stats));
        if(stats.frame.x!=slot.serial || stats.frame.y!=m_State->m_GIRegions.size())
            throw std::runtime_error("GI queue statistics identity mismatch");
        auto work=slot.work;
        // 只把同一实际输入附在这份退役 GPU 统计上；不拿最新 getter 补旧批次。
        if(!work.queueInput.available || work.queueInput.queueInputSerial32!=stats.frame.x ||
            work.queueInput.regionCount!=stats.frame.y || work.queueInput.renderFrameSerial!=work.renderFrameNumber)
            work.queueInput={};
        for(uint32_t index=0;index<stats.frame.y;++index)
        {
            const auto& result=stats.regions[index];auto& regionWork=work.regions[index];
            regionWork.probeUpdates=result.jobs.x;regionWork.primaryRays=result.rays.x;
            regionWork.hardwareRays=result.rays.y;regionWork.worldRays=result.rays.z;
            regionWork.completedProbes=result.jobs.y;regionWork.failedProbes=result.jobs.z;
            regionWork.reusedGeometry=result.jobs.w;regionWork.lightingDirections=result.rays.w;
            regionWork.queryFailures=result.failures;
            regionWork.schedulingDemand=result.demand;
            regionWork.fixedWorld=m_State->settings.mode==VansGIMode::FixedWorldDDGI;
            if(regionWork.fixedWorld)
            {
                regionWork.logicalProbes=m_State->m_GIRegions[index].physicalProbeCount;
                regionWork.physicalProbes=uint32_t(m_State->m_GIRegions[index].probeStateBuffer.GetBufferSize()/48u);
                regionWork.missingResidency=result.residency.x-result.residency.y;
                regionWork.newResidency=result.residency.y;
                regionWork.requestedProbes=result.fixedWorld.x+regionWork.missingResidency;
                regionWork.residentProbes=result.fixedWorld.y;regionWork.eligibleProbes=result.fixedWorld.z;
                regionWork.publishedEligible=result.fixedWorld.w;
                regionWork.offscreenPublications=result.residency.z;regionWork.maximumEligibleAge=result.residency.w;
                regionWork.residencyPressure=result.pressure;
                regionWork.transportRequests=result.transport;
                regionWork.support=result.support;
            }
        }
        m_WorkPublication->PublishProbes(work);
    }
    if(it != m_State->m_QueueReadbacks.end())
    {
        it->work = {};
        it->fence = VK_NULL_HANDLE;
    }
}

void VansGraphics::VansRayTracing::DiscardGIProbeUpdate(uint64_t ownerRenderFrameSerial)
{
    InvalidateRecordedGIQueueInput();
    // 新帧尚未 Prepare 时的失败不能丢弃上一帧已经提交的反馈批次。
    if (m_State->m_GIRecordingFence == VK_NULL_HANDLE ||
        m_State->m_GIRecordingOwner != ownerRenderFrameSerial) return;
    // A cancelled frame may still have submitted its update. Keep diagnostic
    // storage alive until a later completed update or the drained scene teardown.
    auto& slot = m_State->m_QueueReadbacks.at(m_State->m_QueueSlot);
    if(slot.fence == m_State->m_GIRecordingFence && !slot.work.available)
        slot.fence = VK_NULL_HANDLE;
    auto& requests = m_State->m_RecordedQueueRequests;
    m_State->m_QueueEvents.insert(m_State->m_QueueEvents.begin(),requests.events.begin(),requests.events.end());
    m_State->m_PendingQueryRegionResets |= requests.regionResets;
    m_State->m_PendingQueueCpuEventSourceMask |= requests.sourceMask;
    m_State->m_PendingWorldResidencyRefresh |= requests.worldResidencyRefresh;
    for(size_t index=0;index<m_State->m_GIRegions.size();++index)
    {
        auto& region=m_State->m_GIRegions[index];
        // fixed-world 录制前已把逻辑 probe 换为物理 slot，重试保持同一地址域。
        auto& pending=m_State->m_AtlasResidency.IsFixedWorld()?region.pendingSlotClears:region.pendingStateClears;
        const auto& recorded=requests.stateClears[index];
        pending.insert(pending.end(),recorded.begin(),recorded.end());
    }
    requests = {};
    m_State->m_GIRecordingFence = VK_NULL_HANDLE;m_State->m_GIRecordingOwner = 0;
    m_State->m_RecordedGIFrameWork = {};m_State->m_GIFrameWorkComplete = false;
    // 页表/高度上传可能仅完成录制或部分执行，不能继续相信 CPU 的已发布标记。
    if (m_State->world) m_State->world->InvalidateSources();
    // 被取消或失败的提交没有可靠回读；下一批从完整方向周期重建。
    QueueProbeGeometryReset(GIQueueCpuCancelledFrameReset);
    m_State->m_FullSamplingPublication=true;
    // 已录制的页表/滚动上传可能未执行，重新排队而非信任 CPU 已消费的 pending 标记。
    m_State->m_PendingResidencyData=m_State->m_AtlasResidency.GPUData();
    std::vector<GIResolvedRegion> resolved;
    for(size_t index=0;index<m_State->m_GIRegions.size();++index)
    {
        auto& region=m_State->m_GIRegions[index];resolved.push_back(region.resolved);
        const auto& placed=m_State->m_GIRegions[index].placedProbes;
        region.pendingStateClears.insert(region.pendingStateClears.end(),placed.begin(),placed.end());
    }
    QueueLayoutParameters(resolved);
}

void VansGraphics::VansRayTracing::PrepareGIProbeUpdate(
	const VansRenderLightFrameData& lightFrame,
	VansSSGIHistory& ssgiHistory, VkFence completionFence,
    const VansGILightingContentChanges& contentChanges, uint64_t ownerRenderFrameSerial)
{
    VANS_CPU_SCOPE(GIProfileScope(GICostStage::ProbePrepare));
    if (!m_State->m_RTResourcesReady || m_State->m_GIRegions.empty())
        return;

    if (m_State->m_GIRecordingFence != VK_NULL_HANDLE || completionFence == VK_NULL_HANDLE)
        throw std::runtime_error("GI recording reused before resolving its submission");
    // 材质编辑也可能改变覆盖和单面命中，必须等上一批反馈退役后重建两类历史。
    if (m_State->m_ClothLightingChanged)
    {
        QueueProbeGeometryReset(GIQueueCpuClothMaterialReset);
        m_State->m_FullSamplingPublication=true;
        ssgiHistory.Invalidate();
        m_State->m_ClothLightingChanged = false;
    }
    PrepareWorldUpdates();
    if(m_State->m_PendingQueryRegionResets!=0u)ssgiHistory.Invalidate();
    // 先准备 CPU 页表，再登记本次录制；后续准备失败同样执行取消恢复。
    m_State->m_GIRecordingFence = completionFence;
    m_State->m_GIRecordingOwner = ownerRenderFrameSerial;
    m_State->m_RecordedGIFrameWork = {};m_State->m_GIFrameWorkComplete = false;
    const auto lightingChanges = m_State->m_LightingChanges.Update(lightFrame, contentChanges);
    auto& localLightDiff=m_State->m_RecordedGIFrameWork.queueInput.localLightDiff;
    localLightDiff=lightingChanges.localLightDiff;
    localLightDiff.preparationRenderFrameSerial=m_State->queueDevice?m_State->queueDevice->GetFrameRecordingSerial():0u;
    if(localLightDiff.preparationRenderFrameSerial==0u)localLightDiff.available=false;
    // 表面纹理和自发光编辑使命中材质失效；灯光及其投影纹理变化只需重光照。
    if(contentChanges.surfaces>0.0f)QueueProbeGeometryReset(GIQueueCpuSurfaceContentReset);
    auto notifyScreenLighting = [&](const VansGILightingChanges& changes)
    {
        if (!changes.Any()) return;
        float gatherReach = 0.0f;
        if (!changes.global)
            for (const auto& region : m_State->m_GIRegions)
            {
                const float spacing = std::max({region.resolved.probeSpacing,
                    m_State->settings.placement.maxProbeSpacing, m_State->settings.placement.parentProbeMaxSize});
                // 世界传输与屏幕查询分别给出实际 reach，再加插值/偏移支持。
                const float baseDistance = region.resolved.trace.maxDistance;
                const float probeReach = std::max(baseDistance, region.constants.gridParams.w);
                const float screenReach = std::max(ResolveSSGIScreenTraceDistance(baseDistance),
                    m_State->settings.screenProbeHardwareTraceDistance);
                gatherReach = std::max(gatherReach, screenReach + probeReach + 3.0f * spacing);
            }
        ssgiHistory.NotifyLighting(changes, gatherReach);
    };
    if(lightingChanges.global && lightingChanges.changeAmount>0.f)
    {MarkGIQueueGlobalLighting(GIQueueCpuTrackerGlobalLighting|
        (contentChanges.surfaces>0.f?GIQueueCpuSurfaceContentReset:0u));}
    else if (lightingChanges.local)
    {
        InvalidateLocalLighting(*lightingChanges.local, lightingChanges.changeAmount, false);
        localLightDiff.localActionCalled=true;
    }
    notifyScreenLighting(lightingChanges);
    if (m_State->world)
        if (const auto changed = m_State->world->TakeLightingChanges())
        {
            // 小幅全局变化不能覆盖世界材质的突变；两种请求合并，几何历史保持不变。
            InvalidateLocalLighting({changed->minimum, changed->maximum}, 1.0f, true);
            VansGILightingChanges worldLighting;
            worldLighting.local = VansGILightingBounds{changed->minimum, changed->maximum};
            notifyScreenLighting(worldLighting);
        }
    ssgiHistory.SetProbeLightingInput(m_State->m_LastLightingInputFrame>m_State->m_QueueSerial);
    PrepareProbeQueueInput(completionFence);
    m_State->m_RecordedGIFrameWork.surfaceContentChange=contentChanges.surfaces;
    for(auto& region:m_State->m_GIRegions)region.constants.frameParams.x=float(m_State->m_QueueSerial);

}

void VansGraphics::VansRayTracing::UpdateGIProbe(
	VansVKDevice* device,
	VansVKCommandBuffer* commandBuffer,
	VansMaterialManager* materialManager)
{
    if (!m_State->m_RTResourcesReady || m_State->m_GIRegions.empty())
        return;


	const VkCommandBuffer nativeCommandBuffer = commandBuffer->GetVKCommandBuffer();
	const Vans::VansGpuQueueLane queueLane = device != nullptr && device->IsAsyncComputeEnabled()
		? Vans::VansGpuQueueLane::Compute
		: Vans::VansGpuQueueLane::Graphics;

    std::vector<uint32_t> activeRegions;
    activeRegions.reserve(m_State->m_GIRegions.size());
    for (uint32_t index = 0; index < m_State->m_GIRegions.size(); ++index)
    {
        auto& region = m_State->m_GIRegions[index];
        if (region.workCapacity==0u) continue;
        BindGIPointLightData(index);
        region.constants.frameParams.x = static_cast<float>(region.giUpdateFrameIndex);

        activeRegions.push_back(index);
    }
    if (!activeRegions.empty())
    {
        // 计时包含全部重排成本，不能只报告重排后照明的局部时间。
        VANS_GPU_SCOPE_LANE(nativeCommandBuffer, GIProfileScope(GICostStage::ProbeRadiance), queueLane);
        const auto barrier = [&](VkPipelineStageFlags destination, VkAccessFlags sourceAccess, VkAccessFlags destinationAccess,
            VkPipelineStageFlags source = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT)
        {
            VkMemoryBarrier memory{};
            memory.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
            memory.srcAccessMask = sourceAccess;
            memory.dstAccessMask = destinationAccess;
            commandBuffer->PipelineBarrier(source, destination, { memory });
        };
        barrier(VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT);
        for (uint32_t index : activeRegions)
        {
            const auto& metadata = m_State->m_GIRegions[index].lightingWorkMetadata;
            commandBuffer->FillBuffer(metadata.GetNativeBuffer(), 0, metadata.GetBufferSize(), 0u);
        }
        barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);

        std::vector<VkDescriptorSetLayout> layouts{
            m_Scene->GetGlobalDescriptorSetLayout(), m_State->m_GISamplePositionLightSetLayout };
        std::vector<VkDescriptorSet> sets{ m_Scene->GetGlobalDescriptorSet(), VK_NULL_HANDLE };
        // 同一阶段遍历全部区域，避免把三个全局屏障乘上区域数。
        for (size_t phase = 0; phase < m_State->m_GILightingWorkShaders.size(); ++phase)
        {
            auto& shader = *m_State->m_GILightingWorkShaders[phase];
            commandBuffer->EnsureComputeShader(shader, layouts);
            for (uint32_t index : activeRegions)
            {
                auto& region = m_State->m_GIRegions[index];
                sets[1] = m_State->m_GISamplePositionLightDescriptorSets[index];
                commandBuffer->DispatchComputeIndirect(shader,region.workBuffer.GetNativeBuffer(),
                    phase==1u?offsetof(GIProbeWorkHeader,prefixCommand):offsetof(GIProbeWorkHeader,lightingCommand),
                    sets,phase==0u?&region.constants:nullptr,phase==0u?sizeof(region.constants):0u);
            }
            barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
                VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
        }
        for (uint32_t index : activeRegions)
        {
            auto& region = m_State->m_GIRegions[index];
            const bool useWorld = m_State->world && region.resolved.worldOnly;
            auto& lighting = m_OffscreenLighting ? *m_OffscreenLighting :
                useWorld ? m_State->world->Lighting() : *m_State->m_RayTracingPointLighting;
            sets[1] = m_State->m_GISamplePositionLightDescriptorSets[index];
            if (useWorld)
            {
                layouts.push_back(m_State->world->Layout());
                sets.push_back(m_State->world->Descriptor());
            }
            if (m_OffscreenLighting)
            {
                layouts.push_back(m_OffscreenLightLayout);
                sets.push_back(m_OffscreenLightSet);
            }
            commandBuffer->EnsureComputeShader(lighting, layouts);
            commandBuffer->DispatchComputeIndirect(lighting,region.workBuffer.GetNativeBuffer(),offsetof(GIProbeWorkHeader,lightingCommand),
                sets,&region.constants,sizeof(region.constants));
            if (m_OffscreenLighting) { layouts.pop_back(); sets.pop_back(); }
            if (useWorld) { layouts.pop_back(); sets.pop_back(); }
        }
    }
    // 所有区域已经完成照明；图集彼此独立，但状态写必须等全部图集的旧状态读取完成。
    const auto finishProbeCompute = [&](VkPipelineStageFlags destinationStage,
        VkAccessFlags sourceAccess, VkAccessFlags destinationAccess)
    {
        if (activeRegions.empty()) return;
        VkMemoryBarrier dependency{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        dependency.srcAccessMask = sourceAccess;
        dependency.dstAccessMask = destinationAccess;
        commandBuffer->PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            destinationStage, { dependency });
    };
    finishProbeCompute(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
        VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    for (uint32_t regionIndex : activeRegions)
    {
        GIRegionRuntime& region = m_State->m_GIRegions[regionIndex];
        auto* atlas = m_State->world && region.resolved.worldOnly ?
            &m_State->world->Atlas() : m_State->m_GIVisibilityUpdateShader;
        if (atlas == nullptr) continue;
        BindGIVisibilityData(materialManager, regionIndex);
        commandBuffer->EnsureComputeShader(*atlas, { m_State->m_GIVisibilityUpdateSetLayout });
        {
            VANS_GPU_SCOPE_LANE(nativeCommandBuffer, GIProfileScope(GICostStage::ProbeAtlas), queueLane);
            commandBuffer->DispatchComputeIndirect(*atlas,region.workBuffer.GetNativeBuffer(),offsetof(GIProbeWorkHeader,probeCommand),
                { m_State->m_GIVisibilityUpdateDescriptorSets[regionIndex] },
                &region.constants, sizeof(region.constants));
        }
    }
    // 包括图集读取 ProbeState 的 WAR；不能只把每个区域的状态写提到它自己的图集之后。
    finishProbeCompute(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
        VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    for (uint32_t regionIndex : activeRegions)
    {
        GIRegionRuntime& region = m_State->m_GIRegions[regionIndex];
        auto* state = m_State->world && region.resolved.worldOnly ?
            &m_State->world->State() : m_State->m_GIProbeStateShader;
        if (state != nullptr)
        {
            // 一个工作组归约一个 probe 的完整球面；不再由一个线程串行扫描全部方向。
            BindGIProbeStateData(regionIndex);
            commandBuffer->EnsureComputeShader(*state, { m_State->m_GIProbeStateSetLayout });
            {
                VANS_GPU_SCOPE_LANE(nativeCommandBuffer, GIProfileScope(GICostStage::ProbeState), queueLane);
                commandBuffer->DispatchComputeIndirect(*state,region.workBuffer.GetNativeBuffer(),offsetof(GIProbeWorkHeader,probeCommand),
                    { m_State->m_GIProbeStateDescriptorSets[regionIndex] },
                    &region.constants, sizeof(region.constants));
            }
        }
        ++region.giUpdateFrameIndex;
    }
    finishProbeCompute(VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR |
        (m_State->world ? VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT : 0),
        VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);

    RecordProbeQueueRetirement(*commandBuffer);

	DispatchGIRTPreview(commandBuffer, materialManager);

    // GI atlases are storage-image outputs during the probe update, then
    // sampled by SSGI and Deferred later in the frame.  The intra-update
    // barriers above only protect compute consumers inside the GI scheduler;
    // publish the final atlas contents to downstream screen-space and
    // fragment passes before the render graph samples them.
    VkMemoryBarrier atlasPublishBarrier{};
    atlasPublishBarrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    atlasPublishBarrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    atlasPublishBarrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    commandBuffer->PipelineBarrier(
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
		VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        { atlasPublishBarrier });
    PublishGISamplingState(device, *commandBuffer);
    m_State->m_GIFrameWorkComplete = true;
}

void VansGraphics::VansRayTracing::PublishGISamplingState(
    VansVKDevice* device, VansVKCommandBuffer& command)
{
    const auto& layout = m_State->m_ProbeLayoutBuffer;
    if (!layout.GetNativeBuffer()) return;
    if (layout.GetBufferSize() != m_State->m_SamplingProbeLayoutBuffer.GetBufferSize())
        throw std::runtime_error("GI sampling layout capacity mismatch");
    VANS_GPU_SCOPE_LANE(command.GetVKCommandBuffer(), "GI Sampling Publication",
        device && device->IsAsyncComputeEnabled() ? Vans::VansGpuQueueLane::Compute : Vans::VansGpuQueueLane::Graphics);
    for (const auto& region : m_State->m_GIRegions)
    {
        if (region.probeStateBuffer.GetBufferSize() != region.samplingProbeStateBuffer.GetBufferSize())
            throw std::runtime_error("GI sampling state capacity mismatch");
    }
    VkMemoryBarrier toCopy{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    toCopy.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    toCopy.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT, {toCopy});
    if(m_State->m_FullSamplingPublication)
        command.CopyBuffer(layout.GetNativeBuffer(),m_State->m_SamplingProbeLayoutBuffer.GetNativeBuffer(),0,0,layout.GetBufferSize());
    else if(m_State->m_LayoutParametersChanged)
    {
        const VkDeviceSize offset=VansGIProbeAtlasResidency::HeaderWords*sizeof(glm::uvec4),bytes=m_State->m_GIRegions.size()*5u*sizeof(glm::uvec4);
        command.CopyBuffer(layout.GetNativeBuffer(),m_State->m_SamplingProbeLayoutBuffer.GetNativeBuffer(),offset,offset,bytes);
        if(m_State->m_ScrollDataOffset)
        {
            const VkDeviceSize scroll=VkDeviceSize(m_State->m_ScrollDataOffset)*sizeof(glm::uvec4);
            command.CopyBuffer(layout.GetNativeBuffer(),m_State->m_SamplingProbeLayoutBuffer.GetNativeBuffer(),scroll,scroll,
                m_State->m_GIRegions.size()*2u*sizeof(glm::uvec4));
        }
    }
    if(m_State->m_ResidencyChanged && !m_State->m_FullSamplingPublication)
    {
        const VkDeviceSize offset=VkDeviceSize(m_State->m_ResidencyDataOffset)*sizeof(glm::uvec4);
        command.CopyBuffer(layout.GetNativeBuffer(),m_State->m_SamplingProbeLayoutBuffer.GetNativeBuffer(),offset,offset,
            VkDeviceSize(m_State->m_ResidencyDataWords-m_State->m_DependencyDataWords)*sizeof(glm::uvec4));
    }
    m_State->m_ResidencyChanged=false;
    for (auto& region : m_State->m_GIRegions)
    {
        command.CopyBuffer(region.probeStateBuffer.GetNativeBuffer(), region.samplingProbeStateBuffer.GetNativeBuffer(),
            0, 0, region.probeStateBuffer.GetBufferSize());
        region.samplingStatePendingHistory = true;
    }
    m_State->m_FullSamplingPublication=false; m_State->m_LayoutParametersChanged=false;
    VkMemoryBarrier publish{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    publish.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    publish.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT;
    command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, {publish});
}

void VansGraphics::VansRayTracing::DispatchProbeGeometryCache(VansVKCommandBuffer& command, VansScene& scene, uint32_t index, bool commit)
{
    auto& region=m_State->m_GIRegions.at(index);
    if(region.workCapacity==0u)return;
    BindGIPointLightData(index);
    const bool world=m_State->world && region.resolved.worldOnly;
    auto& shader=world?m_State->world->Geometry():*m_State->m_ProbeGeometryShader;
    std::vector<VkDescriptorSetLayout> layouts{scene.GetGlobalDescriptorSetLayout(),m_State->m_GISamplePositionLightSetLayout};
    std::vector<VkDescriptorSet> sets{scene.GetGlobalDescriptorSet(),m_State->m_GISamplePositionLightDescriptorSets[index]};
    if(world){layouts.push_back(m_State->world->Layout());sets.push_back(m_State->world->Descriptor());}
    command.EnsureComputeShader(shader,layouts);
    auto parameters=region.constants;parameters.traceParams.w=commit?1.0f:0.0f;
    if(commit)
        command.DispatchComputeIndirect(shader,region.workBuffer.GetNativeBuffer(),offsetof(GIProbeWorkHeader,commitCommand),
            sets,&parameters,sizeof(parameters));
    else command.DispatchComputeIndirect(shader,region.workBuffer.GetNativeBuffer(),offsetof(GIProbeWorkHeader,probeCommand),
        sets,&parameters,sizeof(parameters));
}

void VansGraphics::VansRayTracing::RefreshSkyLightingBinding()
{
    if (!m_State) return;
    for (uint32_t index = 0; index < m_State->m_GIRegions.size(); ++index)
    {
        m_State->m_GIRegions[index].giPointLightDescriptorSetIsDirty = true;
        BindGIPointLightData(index);
    }
}

void VansGraphics::VansRayTracing::BindGIPointLightData(uint32_t regionIndex)
{
    if (regionIndex >= m_State->m_GIRegions.size() ||
        regionIndex >= m_State->m_GISamplePositionLightDescriptorSets.size())
    {
        return;
    }

    GIRegionRuntime& region = m_State->m_GIRegions[regionIndex];
    if (!region.giPointLightDescriptorSetIsDirty)
    {
        return;
    }

    auto* rectEmission = m_Scene->GetRectLightRenderResources().EmissiveArray();
	auto* sky = m_Scene->GetSkyLighting().Radiance();
	if (region.visibilityAtlas == nullptr || region.irradianceAtlas == nullptr ||
		(m_Scene->LightingFeatures().rectLight && !rectEmission) || sky == nullptr)
    {
        return;
    }
    VkDescriptorSet descriptorSet = m_State->m_GISamplePositionLightDescriptorSets[regionIndex];

    auto* descManager = VansVKDescriptorManager::GetInstance();
    descManager->BeginDescriptorUpdate();
    descManager->WriteBufferDescriptor(
        descriptorSet,
        GIPL_BINDING_HIT_POSITION,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        {{
            m_State->m_ProbeScratch.hitPositionResult.GetNativeBuffer(),
            0,
            m_State->m_ProbeScratch.hitPositionResult.GetBufferSize()
        }});
    descManager->WriteBufferDescriptor(
        descriptorSet,
        GIPL_BINDING_HIT_NORMAL,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        {{
            m_State->m_ProbeScratch.hitNormalResult.GetNativeBuffer(),
            0,
            m_State->m_ProbeScratch.hitNormalResult.GetBufferSize()
        }});

    descManager->WriteBufferDescriptor(
        descriptorSet,
        GIPL_BINDING_RADIANCE,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        {{
            m_State->m_ProbeScratch.hitRadianceBuffer.GetNativeBuffer(),
            0,
            m_State->m_ProbeScratch.hitRadianceBuffer.GetBufferSize()
        }});
		descManager->WriteBufferDescriptor(
			descriptorSet,
			GIPL_BINDING_EMISSION,
			VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
			{{
				m_State->m_ProbeScratch.hitEmissionResult.GetNativeBuffer(),
				0,
				m_State->m_ProbeScratch.hitEmissionResult.GetBufferSize()
			}});

    descManager->WriteBufferDescriptor(
        descriptorSet,
        GIPL_BINDING_PBR_DATA,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        {{
            m_State->m_ProbeScratch.hitAlbedoRoughnessResult.GetNativeBuffer(),
            0,
            m_State->m_ProbeScratch.hitAlbedoRoughnessResult.GetBufferSize()
        }});

    if (rectEmission)
    {
        auto& rectImage = rectEmission->GetImage();
        descManager->WriteImageDescriptor(descriptorSet, GIPL_BINDING_RECT_EMISSIVE,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            {{rectImage.GetSampler(), rectImage.GetImageView(), rectImage.GetImageLayout()}});
    }

	auto& skyImage = sky->GetImage();
	// Probe miss shading needs raw environment radiance.  The diffuse
	// preconvolution is already an irradiance integral and must not be injected
	// into the Monte-Carlo ray integral a second time.
    descManager->WriteImageDescriptor(
        descriptorSet,
        GIPL_BINDING_ENVIRONMENT_MAP,
        VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        {{
            skyImage.GetSampler(),
            skyImage.GetImageView(),
			VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
        }});

    descManager->WriteImageDescriptor(
        descriptorSet,
        GIPL_BINDING_SHADOW_MAP,
        VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        {{
            VansRenderPassManager::GetInstance()->GetCascadeShadowSampler(),
            VansRenderPassManager::GetInstance()->GetCascadeShadowLayerView(1),  // matches RAYTRACING_CASCADE_INDEX in Common.glsl
            VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
        }});
    descManager->WriteImageDescriptor(
        descriptorSet,
        GIPL_BINDING_PUNCTUAL_SHADOW,
        VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		VansRenderPassManager::GetInstance()->GetPunctualShadowDescriptorInfos());
    std::vector<VkDescriptorImageInfo> visibilityInfos, irradianceInfos, radianceInfos;
    std::vector<VkDescriptorBufferInfo> stateInfos;
    for (uint32_t index = 0; index < kGIMaximumRegionCount; ++index)
    {
        const auto& source = m_State->m_GIRegions[index < m_State->m_GIRegions.size() ? index : 0u];
        visibilityInfos.push_back({source.visibilityAtlas->GetImage().GetSampler(), source.visibilityAtlas->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL});
        irradianceInfos.push_back({source.irradianceAtlas->GetImage().GetSampler(), source.irradianceAtlas->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL});
        radianceInfos.push_back({source.radianceAtlas->GetImage().GetSampler(), source.radianceAtlas->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL});
        stateInfos.push_back({source.probeStateBuffer.GetNativeBuffer(), 0, source.probeStateBuffer.GetBufferSize()});
    }
    descManager->WriteImageDescriptor(descriptorSet, GIPL_BINDING_GI_VISIBILITY, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, visibilityInfos);
    descManager->WriteImageDescriptor(descriptorSet, GIPL_BINDING_IRRADIANCE_ATLAS, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, irradianceInfos);
    descManager->WriteImageDescriptor(descriptorSet, GIPL_BINDING_RADIANCE_ATLAS, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, radianceInfos);
    descManager->WriteBufferDescriptor(descriptorSet, GIPL_BINDING_PROBE_STATE, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, stateInfos);
    descManager->WriteBufferDescriptor(descriptorSet, 14u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        {{ region.workBuffer.GetNativeBuffer(), 0, region.workBuffer.GetBufferSize() }});
    descManager->WriteBufferDescriptor(descriptorSet, 15u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        ProbeLayoutDescriptors(m_State->m_ProbeLayoutBuffer));
    uint32_t geometryBinding=19u;
    for(const auto* buffer:{&region.geometryIdentities,&region.geometryHitCache,&region.geometryMaterialCache,&region.geometryScatterCache})
        descManager->WriteBufferDescriptor(descriptorSet,geometryBinding++,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            {{buffer->GetNativeBuffer(),0,buffer->GetBufferSize()}});
    descManager->WriteBufferDescriptor(descriptorSet,23u,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        {{m_State->m_ProbeAdmission.GetNativeBuffer(),0,m_State->m_ProbeAdmission.GetBufferSize()}});
    descManager->WriteBufferDescriptor(descriptorSet, GIPL_BINDING_LIGHTING_META, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        {{ region.lightingWorkMetadata.GetNativeBuffer(), 0, region.lightingWorkMetadata.GetBufferSize() }});
    descManager->WriteBufferDescriptor(descriptorSet, GIPL_BINDING_LIGHTING_ORDER, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        {{ m_State->m_ProbeScratch.lightingWorkOrder.GetNativeBuffer(), 0, m_State->m_ProbeScratch.lightingWorkOrder.GetBufferSize() }});
    descManager->CommitDescriptorUpdates();
    region.giPointLightDescriptorSetIsDirty = false;
}

void VansGraphics::VansRayTracing::BindGIVisibilityData(VansMaterialManager* materialManager, uint32_t regionIndex)
{
    if (regionIndex >= m_State->m_GIRegions.size() ||
        regionIndex >= m_State->m_GIVisibilityUpdateDescriptorSets.size())
    {
        return;
    }

    GIRegionRuntime& region = m_State->m_GIRegions[regionIndex];
    if (!region.giVisibilityDescriptorSetIsDirty)
    {
        return;
    }

    if (materialManager == nullptr || region.visibilityAtlas == nullptr ||
		region.irradianceAtlas == nullptr)
    {
        return;
    }

    auto* descManager = VansVKDescriptorManager::GetInstance();
    descManager->BeginDescriptorUpdate();
    descManager->WriteBufferDescriptor(
        m_State->m_GIVisibilityUpdateDescriptorSets[regionIndex],
        GI_VISIBILITY_BINDING_HIT_POSITION,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        {{
            m_State->m_ProbeScratch.hitPositionResult.GetNativeBuffer(),
            0,
            m_State->m_ProbeScratch.hitPositionResult.GetBufferSize()
        }});
    descManager->WriteImageDescriptor(
        m_State->m_GIVisibilityUpdateDescriptorSets[regionIndex],
        GI_VISIBILITY_BINDING_RESULT,
        VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
        {{
            region.visibilityAtlas->GetImage().GetSampler(),
            region.visibilityAtlas->GetImage().GetImageView(),
            VK_IMAGE_LAYOUT_GENERAL
        }});
    descManager->WriteBufferDescriptor(
        m_State->m_GIVisibilityUpdateDescriptorSets[regionIndex],
        GI_VISIBILITY_BINDING_RADIANCE,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        {{
            m_State->m_ProbeScratch.hitRadianceBuffer.GetNativeBuffer(),
            0,
            m_State->m_ProbeScratch.hitRadianceBuffer.GetBufferSize()
        }});
    descManager->WriteImageDescriptor(
        m_State->m_GIVisibilityUpdateDescriptorSets[regionIndex],
        GI_VISIBILITY_BINDING_IRRADIANCE,
        VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
        {{
            region.irradianceAtlas->GetImage().GetSampler(),
            region.irradianceAtlas->GetImage().GetImageView(),
            VK_IMAGE_LAYOUT_GENERAL
        }});
    descManager->WriteBufferDescriptor(
        m_State->m_GIVisibilityUpdateDescriptorSets[regionIndex],
        GI_VISIBILITY_BINDING_PROBE_STATE,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        {{ region.probeStateBuffer.GetNativeBuffer(), 0, region.probeStateBuffer.GetBufferSize() }});
    descManager->WriteImageDescriptor(m_State->m_GIVisibilityUpdateDescriptorSets[regionIndex], GI_VISIBILITY_BINDING_RADIANCE_ATLAS,
        VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, {{VK_NULL_HANDLE, region.radianceAtlas->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL}});
    descManager->WriteBufferDescriptor(m_State->m_GIVisibilityUpdateDescriptorSets[regionIndex], GI_VISIBILITY_BINDING_WORK, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        {{ region.workBuffer.GetNativeBuffer(), 0, region.workBuffer.GetBufferSize() }});
    descManager->WriteBufferDescriptor(m_State->m_GIVisibilityUpdateDescriptorSets[regionIndex], GI_VISIBILITY_BINDING_LAYOUT, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        ProbeLayoutDescriptors(m_State->m_ProbeLayoutBuffer));
    if (m_State->world && region.resolved.worldOnly)
    {
        const auto& scatter = m_State->world->ScatterBuffer();
        descManager->WriteBufferDescriptor(m_State->m_GIVisibilityUpdateDescriptorSets[regionIndex], GI_VISIBILITY_BINDING_SCATTER,
            VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, {{scatter.GetNativeBuffer(), 0, scatter.GetBufferSize()}});
    }
    descManager->CommitDescriptorUpdates();
    region.giVisibilityDescriptorSetIsDirty = false;
}

void VansGraphics::VansRayTracing::BindGIProbeStateData(uint32_t regionIndex)
{
    if (regionIndex >= m_State->m_GIRegions.size() || regionIndex >= m_State->m_GIProbeStateDescriptorSets.size())
        return;
    GIRegionRuntime& region = m_State->m_GIRegions[regionIndex];
    if (!region.giProbeStateDescriptorSetIsDirty)
        return;

    auto* descManager = VansVKDescriptorManager::GetInstance();
    const VkDescriptorSet descriptorSet = m_State->m_GIProbeStateDescriptorSets[regionIndex];
    descManager->BeginDescriptorUpdate();
    const auto writeBuffer = [descManager, descriptorSet](uint32_t binding, const VansVKBuffer& buffer)
    {
        descManager->WriteBufferDescriptor(descriptorSet, binding, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            {{ buffer.GetNativeBuffer(), 0, buffer.GetBufferSize() }});
    };
    writeBuffer(0u, m_State->m_ProbeScratch.hitPositionResult);
    writeBuffer(1u, m_State->m_ProbeScratch.hitNormalResult);
    writeBuffer(2u, *GetGIRegionWorkingProbeStateBuffer(regionIndex));
    writeBuffer(3u, region.workBuffer);
    descManager->WriteBufferDescriptor(descriptorSet,4u,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,ProbeLayoutDescriptors(m_State->m_ProbeLayoutBuffer));
    writeBuffer(5u, region.feedbackBuffer);
    writeBuffer(6u, m_State->m_ProbeScratch.hitRadianceBuffer);
    descManager->CommitDescriptorUpdates();
    region.giProbeStateDescriptorSetIsDirty = false;
}

void VansGraphics::VansRayTracing::BindGIRTPreviewData(VansMaterialManager* materialManager)
{
    const GIRegionRuntime* previewRegion = GetPreviewRegion(m_State->settings);
    if (!m_State->m_GIRTPreviewDescriptorSetIsDirty || materialManager == nullptr ||
        m_State->m_GIRTPreviewTextures[0] == nullptr || previewRegion == nullptr ||
        previewRegion->rayTracingResult == nullptr)
    {
        return;
    }

	auto* irradianceAtlas = previewRegion->irradianceAtlas;
	auto* visibilityAtlas = previewRegion->visibilityAtlas;
	if (irradianceAtlas == nullptr || visibilityAtlas == nullptr || m_State->m_GIRTPreviewDescriptorSets.empty())
        return;

    auto* descManager = VansVKDescriptorManager::GetInstance();
    descManager->BeginDescriptorUpdate();
    for (uint32_t mode = 0u; mode < GIRTPreviewModeCount; ++mode)
    {
        const VkDescriptorSet descriptorSet = m_State->m_GIRTPreviewDescriptorSets[mode];

	auto writeWholeBuffer = [&](uint32_t binding, const VansVKBuffer& buffer)
	{
		descManager->WriteBufferDescriptor(
			descriptorSet, binding, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
			{{ buffer.GetNativeBuffer(), 0, buffer.GetBufferSize() }});
	};
	auto writeStorageImage = [&](uint32_t binding, VansTexture* texture)
	{
		descManager->WriteImageDescriptor(
			descriptorSet, binding, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
			{{ texture->GetImage().GetSampler(), texture->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL }});
	};
	auto writeSampledImage = [&](uint32_t binding, VansTexture* texture)
	{
		descManager->WriteImageDescriptor(
			descriptorSet, binding, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
			{{ texture->GetImage().GetSampler(), texture->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL }});
	};

    writeWholeBuffer(GI_RT_PREVIEW_BINDING_HIT_POSITION, m_State->m_ProbeScratch.hitPositionResult);
    writeWholeBuffer(GI_RT_PREVIEW_BINDING_HIT_NORMAL, m_State->m_ProbeScratch.hitNormalResult);
    writeWholeBuffer(GI_RT_PREVIEW_BINDING_HIT_PBR, m_State->m_ProbeScratch.hitAlbedoRoughnessResult);
    writeWholeBuffer(GI_RT_PREVIEW_BINDING_DIRECT_LIGHT, m_State->m_ProbeScratch.hitRadianceBuffer);
	writeStorageImage(GI_RT_PREVIEW_BINDING_RAY_SUMMARY, previewRegion->rayTracingResult);
	writeSampledImage(GI_RT_PREVIEW_BINDING_SH_R, irradianceAtlas);
	writeSampledImage(GI_RT_PREVIEW_BINDING_SH_G, visibilityAtlas);
	writeWholeBuffer(GI_RT_PREVIEW_BINDING_SH_B, previewRegion->probeStateBuffer);
	writeWholeBuffer(9u, previewRegion->workBuffer);
    descManager->WriteBufferDescriptor(descriptorSet,10u,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,ProbeLayoutDescriptors(m_State->m_ProbeLayoutBuffer));
	writeStorageImage(GI_RT_PREVIEW_BINDING_OUTPUT, m_State->m_GIRTPreviewTextures[mode]);
    }
    descManager->CommitDescriptorUpdates();
    m_State->m_GIRTPreviewDescriptorSetIsDirty = false;
}

void VansGraphics::VansRayTracing::DispatchGIRTPreview(
    VansVKCommandBuffer* commandBuffer,
    VansMaterialManager* materialManager)
{
    std::optional<GIRTPreviewRequest> request;
    {
        std::lock_guard<std::mutex> lock(m_PreviewRequestMutex);
        request.swap(m_PendingPreviewRequest);
    }
    if (request) ApplyGIRTPreviewRequest(*request);
    if (m_State->m_GIRTPreviewRequestFrames == 0 || commandBuffer == nullptr ||
        m_State->m_GIRTPreviewShader == nullptr || m_State->m_GIRTPreviewTextures[0] == nullptr)
    {
        return;
    }

    BindGIRTPreviewData(materialManager);
    if (m_State->m_GIRTPreviewDescriptorSetIsDirty || m_State->m_GIRTPreviewDescriptorSets.empty())
        return;

    VkMemoryBarrier sourceBarrier{};
    sourceBarrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    sourceBarrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    sourceBarrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    commandBuffer->PipelineBarrier(
        VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR |
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
            VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        { sourceBarrier });

    const GIRegionRuntime* previewRegion = GetPreviewRegion(m_State->settings);
    if (previewRegion == nullptr) return;
    const bool worldPreview = m_State->world && previewRegion->resolved.worldOnly;
    auto* shader = worldPreview ? m_State->m_GIWorldPreviewShader : m_State->m_GIRTPreviewShader;
    RequireGIResource(shader!=nullptr,"Managed GI world preview shader is unavailable");
    std::vector<VkDescriptorSetLayout> layouts{m_State->m_GIRTPreviewSetLayout};
    if(worldPreview)layouts.push_back(m_State->world->Layout());
    commandBuffer->EnsureComputeShader(*shader,layouts);
    m_State->m_GIRTPreviewRecorded = true;
    for (uint32_t mode = 0u; mode < GIRTPreviewModeCount; ++mode)
    {
        std::vector<VkDescriptorSet> sets{m_State->m_GIRTPreviewDescriptorSets[mode]};
        if(worldPreview)sets.push_back(m_State->world->Descriptor());
        commandBuffer->DispatchCompute(
            *shader,
            (previewRegion->storageDimensions.x + 7u) / 8u,
            (previewRegion->storageDimensions.y + 7u) / 8u,
            1u,
            sets,
            &m_State->m_GIRTPreviewConstants[mode], sizeof(GIRTPreviewPushConstant));
    }

    VkMemoryBarrier previewBarrier{};
    previewBarrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    previewBarrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    previewBarrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    commandBuffer->PipelineBarrier(
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
		VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        { previewBarrier });
    --m_State->m_GIRTPreviewRequestFrames;
}

void VansGraphics::VansRayTracing::CreateGIVisibilityUpdateDescriptorSets(VansVKDevice* device)
{
    RequireGIResource(VansDescriptorSetLayoutFactory::CreateAndAllocate_GIVisibilityUpdate(
        m_State->m_GIVisibilityUpdateSetLayout,
        m_State->m_GIVisibilityUpdateDescriptorSets,
        static_cast<uint32_t>(std::max<size_t>(m_State->m_GIRegions.size(), 1u))), "Failed to allocate GI descriptors");

    for (GIRegionRuntime& region : m_State->m_GIRegions)
        region.giVisibilityDescriptorSetIsDirty = true;
}

void VansGraphics::VansRayTracing::CreateGIProbeStateDescriptorSets(VansVKDevice* device)
{
    RequireGIResource(VansDescriptorSetLayoutFactory::CreateAndAllocate_Custom(
        {
            { 0u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1u, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
            { 1u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1u, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
            { 2u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1u, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
            { 3u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1u, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
            { 4u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, GI_PROBE_LAYOUT_BUFFER_COUNT, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
            { 5u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1u, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
            { 6u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1u, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
        },
        m_State->m_GIProbeStateSetLayout,
        m_State->m_GIProbeStateDescriptorSets,
        static_cast<uint32_t>(std::max<size_t>(m_State->m_GIRegions.size(), 1u))), "Failed to allocate GI descriptors");
    for (GIRegionRuntime& region : m_State->m_GIRegions)
        region.giProbeStateDescriptorSetIsDirty = true;
}

void VansGraphics::VansRayTracing::CreateGIRTPreviewDescriptorSets(VansVKDevice* device)
{
    RequireGIResource(VansDescriptorSetLayoutFactory::CreateAndAllocate_GIRTPreview(
        m_State->m_GIRTPreviewSetLayout,
        m_State->m_GIRTPreviewDescriptorSets,
        GIRTPreviewModeCount), "Failed to allocate GI descriptors");
    m_State->m_GIRTPreviewDescriptorSetIsDirty = true;
}

bool VansGraphics::VansRayTracing::PrepareClothMaterialUpdates(const VansRenderMaterialFrameData& frame)
{
    if (m_State->m_ClothInstanceUpdates.empty()) return true;
    if (!frame.prepared || !frame.pbr.bytes || !frame.cloth.bytes || frame.pbr.elementStride != sizeof(VansBasePBRParam) ||
        frame.cloth.elementStride != sizeof(VansClothGPUParam)) return false;
    // 先检查完整批次，禁止只更新部分实例。
    for (const auto& update : m_State->m_ClothInstanceUpdates)
    {
        const size_t count = size_t(update.material.clothMaterialIndex) + 1u;
        if (count > frame.pbr.bytes->size() / sizeof(VansBasePBRParam) ||
            count > frame.cloth.bytes->size() / sizeof(VansClothGPUParam)) return false;
    }
    for (auto& update : m_State->m_ClothInstanceUpdates)
    {
        const uint32_t index = update.material.clothMaterialIndex;
        VansBasePBRParam pbr{};
        VansClothGPUParam cloth{};
        std::memcpy(&pbr, frame.pbr.bytes->data() + size_t(index) * sizeof(pbr), sizeof(pbr));
        std::memcpy(&cloth, frame.cloth.bytes->data() + size_t(index) * sizeof(cloth), sizeof(cloth));
        const glm::vec3 diffuse = pbr.m_albedo * (glm::vec3(1.0f) - glm::vec3(cloth.transmittanceRoughness));
        auto next = GIInstanceMaterialGPU::ResolveCloth(
            update.material.packedTextureIndex & GIInstanceMaterialGPU::TextureIndexMask,
            cloth.flags.x != 0u, cloth.surface.w, cloth.flags.y != 0u,
            {diffuse.x, diffuse.y, diffuse.z}, pbr.m_roughness);
        next.clothMaterialIndex = index;
        if (std::memcmp(&next, &update.material, sizeof(next)) != 0) m_State->m_ClothLightingChanged = true;
        update.material = next;
    }
    return true;
}

bool VansGraphics::VansRayTracing::ApplyInstanceMaterialsAtIdle(VansMaterialManager& manager,
    const VansRayTracingGeometry& current, VansRayTracingMaterialBindings& candidate)
{
    if (!m_State->hasHardwareGeometry)
        return true;

    auto& buffer = m_State->m_TLASInstanceMaterialBuffer;
    const auto bytes = candidate.instances.size() * sizeof(GIInstanceMaterialGPU);
    if (!bytes || bytes != buffer.GetBufferSize() || !m_State->m_RayTextureTable || !buffer.PersistentMap())
        return false;
    for (const auto& cloth : m_State->m_ClothInstanceUpdates)
    {
        if (cloth.instanceIndex >= candidate.instances.size())
            return false;
        auto& next = candidate.instances[cloth.instanceIndex];
        const auto base = next.packedTextureIndex & GIInstanceMaterialGPU::TextureIndexMask;
        next = cloth.material;
        next.packedTextureIndex = (next.packedTextureIndex & ~GIInstanceMaterialGPU::TextureIndexMask) | base;
    }

    std::shared_ptr<VansVKBindlessTextureTable> nextView;
    if (current.textureBindings != candidate.textures)
    {
        nextView = manager.CreateBindlessTextureTable(candidate.textures);
        if (std::any_of(nextView->Textures().begin(), nextView->Textures().end(), [](VansTexture* texture)
            { return !texture || !texture->GetImage().GetImageView() || !texture->GetImage().GetSampler(); }))
            return false;
        manager.ReuseBindlessTextureViewReplicas(*nextView, *m_State->m_RayTextureTable);
    }

    if (!buffer.SetBufferData(candidate.instances.data(), 0, bytes))
        return false;
    for (auto& cloth : m_State->m_ClothInstanceUpdates)
        cloth.material = candidate.instances[cloth.instanceIndex];
    if (nextView)
        m_State->m_RayTextureTable = std::move(nextView);
    return true;
}

void VansGraphics::VansRayTracing::InvalidateClothTextureDescriptors(VansScene& scene,
    const std::vector<VansMaterialTextureBinding>& bindings)
{
    for (auto& region : m_State->m_GIRegions) region.rayTracingDescriptorSetIsDirty.fill(true);
    if (m_State->m_RayTextureTable)
        scene.GetMaterialManager()->RefreshBindlessTextureView(*m_State->m_RayTextureTable, bindings);
    m_State->m_ClothLightingChanged = true;
}

bool VansGraphics::VansRayTracing::SamplesImage(VansScene& scene, VkImageView image) const
{
    return m_State->m_RayTextureTable &&
        scene.GetMaterialManager()->BindlessTextureViewSamplesImage(*m_State->m_RayTextureTable, image);
}

void VansGraphics::VansRayTracing::AppendFrameResources(VansFrameSubmitNode& node,
    VkPipelineStageFlags stages, VansGIFrameAccess mode) const
{
    const bool trace = mode == VansGIFrameAccess::Trace || mode == VansGIFrameAccess::Combined;
    const bool update = mode == VansGIFrameAccess::ProbeUpdate || mode == VansGIFrameAccess::Combined;
    const bool receiver = mode == VansGIFrameAccess::Receiver || mode == VansGIFrameAccess::Combined;
    const auto buffer = [&](const std::string& name, const VansVKBuffer& value, bool write, bool transfer = false, bool host = false, bool indirect = false)
    {
        if (!value.GetNativeBuffer()) return;
        VkAccessFlags access = VK_ACCESS_SHADER_READ_BIT | (write ? VK_ACCESS_SHADER_WRITE_BIT : 0u);
        if (transfer) access |= VK_ACCESS_TRANSFER_READ_BIT | (write ? VK_ACCESS_TRANSFER_WRITE_BIT : 0u);
        if (host) access = VK_ACCESS_TRANSFER_WRITE_BIT;
        if (indirect) access |= VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
        node.resources.push_back({name, stages | (indirect ? VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT : 0u), access, VK_IMAGE_LAYOUT_UNDEFINED, false, write,
            true, host, VansPhysicalResourceIdentity::ForBuffer(value.GetNativeBuffer())});
    };
    const auto image = [&](const std::string& name, VansTexture* value, bool write)
    {
        if (!value || !value->GetImage().GetImage()) return;
        node.resources.push_back({name, stages,
            VK_ACCESS_SHADER_READ_BIT | (write ? VK_ACCESS_SHADER_WRITE_BIT : 0u),
            VK_IMAGE_LAYOUT_GENERAL, true, write, true, false,
            VansPhysicalResourceIdentity::ForImage(value->GetImage().GetImage())});
    };
    // Trace 的失效清除可修改状态与布局；消费者只能读取已发布版本。
    const auto info = [](const VansVKBuffer& value)
    { return VkDescriptorBufferInfo{value.GetNativeBuffer(), 0, value.GetBufferSize()}; };
    VansGIFrameSubmission::AppendProbeLayoutAccess(node, mode, stages,
        info(m_State->m_ProbeLayoutBuffer), info(m_State->m_SamplingProbeLayoutBuffer),
        info(m_State->m_ProbeTopologyBuffer),m_State->m_DependencyDataWords!=0u);
    if(trace)buffer("GIProbeAdmission",m_State->m_ProbeAdmission,true,true);
    // One physical queue-owned scratch is reused by allocation only. The ledger
    // orders its prior readers/writers before a subsequent frame can overwrite it.
    if(trace)buffer("GIQueueAvailability",m_State->m_QueueAvailability,true);
    if(trace)buffer("GIDemandNodeLevels",m_State->m_DemandNodeLevels,true,true);
    if(trace||update)
    {
        buffer("GIQueueInput",m_State->m_QueueInput,trace,trace);
        buffer("GIQueueStorage",m_State->m_QueueStorage,trace,trace);
        buffer("GIQueueStats",m_State->m_QueueStats,true,true);
        if(update && !m_State->m_QueueReadbacks.empty())
            buffer("GIQueueStatsReadback",m_State->m_QueueReadbacks[m_State->m_QueueSlot].buffer,true,true,true);
    }
    if(update || receiver)
        buffer("GIProbeLightingFeedback",m_State->m_QueueLightingFeedback,update);
    if(trace||update)
    {
        buffer("GIHitDistance",m_State->m_ProbeScratch.hitPositionResult,trace);
        buffer("GIHitNormal",m_State->m_ProbeScratch.hitNormalResult,trace);
        buffer("GIHitMaterial",m_State->m_ProbeScratch.hitAlbedoRoughnessResult,trace);
        buffer("GIHitEmission",m_State->m_ProbeScratch.hitEmissionResult,trace);
        buffer("GIHitRadiance",m_State->m_ProbeScratch.hitRadianceBuffer,true);
    }
    if(update)buffer("GILightingOrder",m_State->m_ProbeScratch.lightingWorkOrder,true);

    if (trace || receiver)
    {
        buffer("GITraceGeometry", m_State->m_TraceGeometryData, false);
        buffer("GIInstanceGeometry", m_State->m_BLASInstanceBuffer, false);
        buffer("GIInstanceMaterials", m_State->m_TLASInstanceMaterialBuffer, trace, trace);
    }
    for (size_t index = 0; index < m_State->m_GIRegions.size(); ++index)
    {
        const auto& region = m_State->m_GIRegions[index];
        const auto suffix = std::to_string(index);
        VansGIFrameSubmission::AppendProbeStateAccess(node, mode, stages, suffix,
            info(region.probeStateBuffer), info(region.samplingProbeStateBuffer), info(region.previousProbeStateBuffer));
        if (!trace || update)
        {
            image("GIRegionIrradiance" + suffix, region.irradianceAtlas, update);
            image("GIRegionVisibility" + suffix, region.visibilityAtlas, update);
            image("GIRegionRadiance" + suffix, region.radianceAtlas, update);
        }
        if (trace || update)
        {
            buffer("GIRegionWork" + suffix, region.workBuffer, trace, trace, false, true);
            buffer("GIQueueControl"+suffix,region.queueControl,true,trace);
            buffer("GIGeometryIdentity"+suffix,region.geometryIdentities,trace);
            buffer("GIGeometryHitCache"+suffix,region.geometryHitCache,trace);
            buffer("GIGeometryMaterialCache"+suffix,region.geometryMaterialCache,trace);
            buffer("GIGeometryScatterCache"+suffix,region.geometryScatterCache,trace);
            image("GIRaySummary" + suffix, region.rayTracingResult, trace);
        }
        else if(m_State->settings.mode==VansGIMode::FixedWorldDDGI)
            buffer("GIQueueControl"+suffix,region.queueControl,false);
        if (update)
        {
            buffer("GILightingMetadata" + suffix, region.lightingWorkMetadata, true, true);
            buffer("GIProbeFeedback" + suffix, region.feedbackBuffer, true, true);

        }
    }
    if (update && m_State->m_GIRTPreviewRecorded)
        for (size_t index = 0; index < m_State->m_GIRTPreviewTextures.size(); ++index)
            image("GIPreview" + std::to_string(index), m_State->m_GIRTPreviewTextures[index], true);
    if (m_State->world && (trace || update || receiver))
        m_State->world->AppendFrameResources(node, stages, trace ? VansGIWorldFrameAccess::Trace :
            update ? VansGIWorldFrameAccess::Lighting : VansGIWorldFrameAccess::Sample);
}

void VansGraphics::VansRayTracing::RecordGIProbeInputs(VansVKDevice* device, VansVKCommandBuffer* commandBuffer)
{
    if (!m_State->m_RTResourcesReady || m_State->m_GIRegions.empty())
        return;
    static_assert(VansGIProbeFrameWork{}.regions.size()==kGIMaximumRegionCount);
    auto& recorded=m_State->m_RecordedGIFrameWork;
    const float surfaceContentChange=recorded.surfaceContentChange;
    const auto localLightDiff=recorded.queueInput.localLightDiff;
    recorded={};m_State->m_GIFrameWorkComplete=false;m_State->m_GIRTPreviewRecorded=false;
    recorded.geometryResetMask=m_State->m_QueueFrame.events.w;
    recorded.supportViewGuard=m_State->m_QueueFrame.supportViewGuard;
    recorded.surfaceContentChange=surfaceContentChange;
    recorded.queueInput.localLightDiff=localLightDiff;
    recorded.renderFrameNumber=device->GetFrameRecordingSerial();
    recorded.profilerFrameIndex=Vans::VansGpuProfiler::Get().GetRecordingFrameIndex();
    recorded.regionCount=uint32_t(m_State->m_GIRegions.size());
    if(m_State->world){recorded.world=m_State->world->RecordUpdates(*commandBuffer);recorded.worldRecorded=true;}
    RecordWorldProbeInvalidation(*commandBuffer);

    // Make prior AS build/updates visible to RT stage (use a memory barrier)
    {
        VkMemoryBarrier mb{};
        mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        mb.srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR | VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR |
            VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_HOST_WRITE_BIT;
        mb.dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        commandBuffer->PipelineBarrier(
            VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_HOST_BIT,
            VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR,
            { mb });
    }

    // 与现有 RT -> GI 提交链共同排序，不在 CPU 修改仍可能被上一帧读取的 SSBO。
    VkMemoryBarrier workToTransfer{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    workToTransfer.srcAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    workToTransfer.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    commandBuffer->PipelineBarrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, {workToTransfer});
    const std::array<glm::uvec4,2> admission{{
        {m_State->settings.placement.maxRaysPerFrame,GI_PROBE_LIGHTING_TEXELS_PER_FRAME,
            m_State->settings.placement.maxProbeUpdatesPerFrame,0u},glm::uvec4(0u)}};
    commandBuffer->UpdateBuffer(m_State->m_ProbeAdmission.GetNativeBuffer(),0,sizeof(admission),admission.data());
    recorded.probeUploadBytes+=sizeof(admission);
    // 每个布料实例 32 B，随现有 GI 命令提交；重复记录使丢帧/丢弃提交不产生失效状态。
    for (const auto& update : m_State->m_ClothInstanceUpdates)
    {
        commandBuffer->UpdateBuffer(m_State->m_TLASInstanceMaterialBuffer.GetNativeBuffer(),
            VkDeviceSize(update.instanceIndex) * sizeof(GIInstanceMaterialGPU), sizeof(update.material), &update.material);
        recorded.probeUploadBytes+=sizeof(update.material);
    }
    if(!m_State->m_PendingResidencyData.empty())
    {
        const auto& data=m_State->m_PendingResidencyData;
        // vkCmdUpdateBuffer 最大 64 KiB；大型布局按块上传页表。
        for(size_t first=0;first<data.size();first+=4096u)
        {
            const auto words=std::min(size_t(4096),data.size()-first);
            commandBuffer->UpdateBuffer(m_State->m_ProbeLayoutBuffer.GetNativeBuffer(),
                (m_State->m_ResidencyDataOffset+first)*sizeof(glm::uvec4),words*sizeof(glm::uvec4),data.data()+first);
        }
        recorded.probeUploadBytes+=data.size()*sizeof(glm::uvec4);m_State->m_ResidencyChanged=true;
        m_State->m_PendingResidencyData.clear();
    }
    if (!m_State->m_PendingLayoutRegionData.empty())
    {
        commandBuffer->UpdateBuffer(m_State->m_ProbeLayoutBuffer.GetNativeBuffer(), VansGIProbeAtlasResidency::HeaderWords * sizeof(glm::uvec4),
            m_State->m_PendingLayoutRegionData.size() * sizeof(glm::uvec4), m_State->m_PendingLayoutRegionData.data());
        recorded.probeUploadBytes+=m_State->m_PendingLayoutRegionData.size()*sizeof(glm::uvec4);
        m_State->m_LayoutParametersChanged=true;
        m_State->m_PendingLayoutRegionData.clear();
    }
    if (!m_State->m_PendingScrollData.empty())
    {
        commandBuffer->UpdateBuffer(m_State->m_ProbeLayoutBuffer.GetNativeBuffer(), m_State->m_ScrollDataOffset * sizeof(glm::uvec4),
            m_State->m_PendingScrollData.size() * sizeof(glm::uvec4), m_State->m_PendingScrollData.data());
        recorded.probeUploadBytes+=m_State->m_PendingScrollData.size()*sizeof(glm::uvec4);
        m_State->m_LayoutParametersChanged=true;
        m_State->m_PendingScrollData.clear();
    }
    for(uint32_t index=0;index<m_State->m_GIRegions.size();++index)
    {auto& work=recorded.regions[index];const auto& region=m_State->m_GIRegions[index];
        work.stableId=region.resolved.stableId;work.physicalProbes=region.physicalProbeCount;}
}

void VansGraphics::VansRayTracing::DispatchRayTracing(VansVKDevice* device, VansVKCommandBuffer* commandBuffer, VansScene* scene)
{
    if (!m_State->m_RTResourcesReady || m_State->m_GIRegions.empty())
    {
        return;
    }
    if (!m_State->m_GIRecordingFence)
        throw std::logic_error("GI queue frame was not prepared");
    RecordGIProbeInputs(device, commandBuffer);
    auto& recorded = m_State->m_RecordedGIFrameWork;
    const auto queueLane = device->IsAsyncComputeEnabled()
        ? Vans::VansGpuQueueLane::Compute : Vans::VansGpuQueueLane::Graphics;
    VansVKRayTracingPipeline* vansPipeline = m_OffscreenRayPipeline.get();
    if (!vansPipeline && m_State->hasHardwareGeometry)
        vansPipeline = m_State->m_VansRayTracingShader->GetRayTracingPipeline(device, {m_State->m_RayTracingSetLayout});
    // All layout/instance/world uploads precede the current-frame bias measurement.
    if (m_State->settings.mode == VansGIMode::FixedWorldDDGI)
        device->UpdateGIReceiverBias(*commandBuffer);
    RecordProbeQueue(*commandBuffer);
    recorded.probeUploadBytes+=m_State->m_QueueInputData.size();
    VkMemoryBarrier workToRead{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    workToRead.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    workToRead.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
    commandBuffer->PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT, {workToRead});
    for(uint32_t index=0;index<m_State->m_GIRegions.size();++index)DispatchProbeGeometryCache(*commandBuffer,*scene,index,false);
    VkMemoryBarrier geometryPrepared{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    geometryPrepared.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;
    geometryPrepared.dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
    commandBuffer->PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT|VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,{geometryPrepared});
    // ReceiverBias binds its own RT pipeline; TraceRays does not restore one from its SBT.
    if(vansPipeline)commandBuffer->BindRayTracingPipeline(*vansPipeline);
    for (uint32_t regionIndex = 0; regionIndex < m_State->m_GIRegions.size(); ++regionIndex)
    {
        GIRegionRuntime& region = m_State->m_GIRegions[regionIndex];
        if(region.workCapacity==0u)continue;
        if (vansPipeline && BindRayTracingData(device, scene, regionIndex))
        {
        commandBuffer->BindRayTracingDescriptorSets(
            *vansPipeline,
            0,
            { m_State->m_RayTracingDescriptorSets[device->GetFrameResourceSlot()*m_State->m_GIRegions.size()+regionIndex] });
        commandBuffer->UpdateRayTracingPushConstants(
            *vansPipeline,
            VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_ANY_HIT_BIT_KHR |
                VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR | VK_SHADER_STAGE_MISS_BIT_KHR,
            0,
            m_State->m_VansRayTracingShader->GetPushConstantSize(),
            &region.constants);

        {
            // 混合几何追踪分开计时；原父范围仍包含上传与屏障，不能重复累加。
            VANS_GPU_SCOPE_LANE(commandBuffer->GetVKCommandBuffer(), GIProfileScope(GICostStage::ProbeHardwareTrace), queueLane);
            if(device->SupportsIndirectRayTracing())
                commandBuffer->TraceRaysIndirect(*vansPipeline,region.workBuffer.GetDeviceAddress(device->GetLogicDevice())+
                    offsetof(GIProbeWorkHeader,traceCommand));
            else
                commandBuffer->TraceRays(*vansPipeline,region.workCapacity*region.directionStride,1u,1u);
        }

        // Barrier: RT shader writes hit buffers before GI point-light compute reads them.
        {
            VkMemoryBarrier rtToComputeBarrier{};
            rtToComputeBarrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
            rtToComputeBarrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            rtToComputeBarrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | (m_State->world ? VK_ACCESS_SHADER_WRITE_BIT : 0);
            commandBuffer->PipelineBarrier(
                VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                { rtToComputeBarrier });
        }

        }
        if(m_State->world && region.resolved.worldOnly)
        {
            BindGIPointLightData(regionIndex);
            auto& shader=m_State->world->Trace();
            commandBuffer->EnsureComputeShader(shader,{scene->GetGlobalDescriptorSetLayout(),m_State->m_GISamplePositionLightSetLayout,m_State->world->Layout()});
            {
                VANS_GPU_SCOPE_LANE(commandBuffer->GetVKCommandBuffer(), GIProfileScope(GICostStage::ProbeWorldTrace), queueLane);
                commandBuffer->DispatchComputeIndirect(shader,region.workBuffer.GetNativeBuffer(),offsetof(GIProbeWorkHeader,worldCommand),
                    {scene->GetGlobalDescriptorSet(),m_State->m_GISamplePositionLightDescriptorSets[regionIndex],m_State->world->Descriptor()},
                    &region.constants,sizeof(region.constants));
            }
            VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};ready.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;ready.dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
            commandBuffer->PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,{ready});
        }

    }
    for(uint32_t index=0;index<m_State->m_GIRegions.size();++index)DispatchProbeGeometryCache(*commandBuffer,*scene,index,true);
    VkMemoryBarrier geometryCommitted{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    geometryCommitted.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;
    geometryCommitted.dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
    commandBuffer->PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,{geometryCommitted});
}

void VansGraphics::VansRayTracing::CreateRayTraceDescriptorSets(VansVKDevice* device, int blasMeshCount)
{
    const VkShaderStageFlags queryStage = device->SupportsRayQuery() ? VK_SHADER_STAGE_COMPUTE_BIT : 0u;
    const uint32_t blasDescriptorCount = static_cast<uint32_t>(std::max(blasMeshCount, 1));

    VkDescriptorSetLayoutBinding tlasBinding =
    {
        RT_BINDING_TLAS,
        VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR,
        1,
        VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR | queryStage,
        nullptr
    };
    VkDescriptorSetLayoutBinding resultBinding =
    {
        PassBinding::UAV_IMAGE_0,
        VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
        1,
        VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR,
        nullptr
    };
    VkDescriptorSetLayoutBinding hitPositionResultBinding =
    {
        PassBinding::BUFFER_2,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        1,
        VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR,
        nullptr
    };
    VkDescriptorSetLayoutBinding hitNormalResultBinding =
    {
        PassBinding::BUFFER_6,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        1,
        VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR,
        nullptr
    };

    //blas data buffer
    VkDescriptorSetLayoutBinding vertexDataBuffer =
    {
        PassBinding::BUFFER_3,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        blasDescriptorCount,
        VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR | VK_SHADER_STAGE_ANY_HIT_BIT_KHR | queryStage,
        nullptr
    };

    VkDescriptorSetLayoutBinding indexDataBuffer =
    {
        PassBinding::BUFFER_4,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        blasDescriptorCount,
        VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR | VK_SHADER_STAGE_ANY_HIT_BIT_KHR | queryStage,
        nullptr
    };

    //instance data buffer
    VkDescriptorSetLayoutBinding instanceDataBuffer =
    {
        PassBinding::BUFFER_5,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        1,
        VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR | VK_SHADER_STAGE_ANY_HIT_BIT_KHR | queryStage,
        nullptr
    };
    //instance texture index buffer
    VkDescriptorSetLayoutBinding instanceMaterialDataBuffer =
    {
        PassBinding::BUFFER_7,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        1,
        VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR | VK_SHADER_STAGE_ANY_HIT_BIT_KHR | queryStage,
        nullptr
    };

    //instance texture index buffer
    VkDescriptorSetLayoutBinding hitPBRAlbedoRoughnessDataBuffer =
    {
        PassBinding::BUFFER_8,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        1,
        VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR,
        nullptr
    };

    VkDescriptorSetLayoutBinding probeStateDataBuffer =
    {
        9u,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        1,
        VK_SHADER_STAGE_RAYGEN_BIT_KHR,
        nullptr
    };

	VkDescriptorSetLayoutBinding instanceGIEmissionDataBuffer =
	{
		10u,
		VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
		1,
		VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR | VK_SHADER_STAGE_RAYGEN_BIT_KHR | queryStage,
		nullptr
	};

	VkDescriptorSetLayoutBinding hitEmissionDataBuffer =
	{
		11u,
		VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
		1,
		VK_SHADER_STAGE_RAYGEN_BIT_KHR,
		nullptr
	};


	//bindless texture array
    VkDescriptorSetLayoutBinding bindlessTextureArrayBinding =
    {
        GLOBAL_BINDING_BINDLESS_TEXTURES,
        VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        MAX_BINDLESS_TEXTURES,
        VK_SHADER_STAGE_RAYGEN_BIT_KHR |
        VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR |
        VK_SHADER_STAGE_ANY_HIT_BIT_KHR |
        VK_SHADER_STAGE_MISS_BIT_KHR |
        VK_SHADER_STAGE_COMPUTE_BIT,
        nullptr
	};
    

	RequireGIResource(VansDescriptorSetLayoutFactory::CreateAndAllocate_Custom(
        {
            tlasBinding,
            resultBinding,
            hitPositionResultBinding,
            vertexDataBuffer, 
            indexDataBuffer ,
            instanceDataBuffer,
            hitNormalResultBinding,
            instanceMaterialDataBuffer,
            bindlessTextureArrayBinding,
            hitPBRAlbedoRoughnessDataBuffer,
			probeStateDataBuffer,
			instanceGIEmissionDataBuffer,
			hitEmissionDataBuffer,
            {12u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1u, VK_SHADER_STAGE_RAYGEN_BIT_KHR, nullptr},
            {13u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, GI_PROBE_LAYOUT_BUFFER_COUNT, VK_SHADER_STAGE_RAYGEN_BIT_KHR, nullptr},
            {14u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1u, VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR | VK_SHADER_STAGE_ANY_HIT_BIT_KHR | queryStage, nullptr}
        },
        m_State->m_RayTracingSetLayout,
        m_State->m_RayTracingDescriptorSets,
        static_cast<uint32_t>(std::max<size_t>(m_State->m_GIRegions.size(), 1u))*VansCommandRecordingConfig::MaximumFramesInFlight), "Failed to allocate GI descriptors");
    
    for (GIRegionRuntime& region : m_State->m_GIRegions)
        region.rayTracingDescriptorSetIsDirty.fill(true);
}

void VansGraphics::VansRayTracing::CreateGIPointLightDescriptorSets(VansVKDevice* device)
{
    RequireGIResource(VansDescriptorSetLayoutFactory::CreateAndAllocate_GIPointLight(
        m_State->m_GISamplePositionLightSetLayout,
        m_State->m_GISamplePositionLightDescriptorSets,
        static_cast<uint32_t>(std::max<size_t>(m_State->m_GIRegions.size(), 1u))), "Failed to allocate GI descriptors");

    for (GIRegionRuntime& region : m_State->m_GIRegions)
        region.giPointLightDescriptorSetIsDirty = true;
}

bool VansGraphics::VansRayTracing::BindRayTracingData(VansVKDevice* device, VansScene* scene, uint32_t regionIndex)
{
    const auto slot = device->GetFrameResourceSlot();
    const auto descriptorIndex = slot * m_State->m_GIRegions.size() + regionIndex;
    if (!m_State->m_RayTextureTable || regionIndex >= m_State->m_GIRegions.size() ||
        descriptorIndex >= m_State->m_RayTracingDescriptorSets.size())
        return false;

    if (!scene->GetMaterialManager()->ApplyBindlessTextureView(*m_State->m_RayTextureTable,
        device->GetLogicDevice(), m_State->m_RayTracingDescriptorSets[descriptorIndex],
        m_State->m_RayTextureReplicas[descriptorIndex]))
        return false;

    auto& region = m_State->m_GIRegions[regionIndex];
    if (!region.rayTracingDescriptorSetIsDirty[slot])
        return true;
    region.rayTracingDescriptorSetIsDirty[slot] = false;

    const auto& geometry = m_OffscreenGeometry ? *m_OffscreenGeometry : scene->GetRayTracingGeometry();
    const auto tlas = geometry.slots.at(slot).top;

    auto* descManager = VansVKDescriptorManager::GetInstance();
    descManager->BeginDescriptorUpdate();
    descManager->WriteBufferDescriptor(
        m_State->m_RayTracingDescriptorSets[descriptorIndex],
        PassBinding::BUFFER_2,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        {{
            m_State->m_ProbeScratch.hitPositionResult.GetNativeBuffer(),
            0,
            m_State->m_ProbeScratch.hitPositionResult.GetBufferSize()
        }});
    descManager->WriteBufferDescriptor(
        m_State->m_RayTracingDescriptorSets[descriptorIndex],
        PassBinding::BUFFER_6,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        {{
            m_State->m_ProbeScratch.hitNormalResult.GetNativeBuffer(),
            0,
            m_State->m_ProbeScratch.hitNormalResult.GetBufferSize()
        }});

    descManager->WriteBufferDescriptor(m_State->m_RayTracingDescriptorSets[descriptorIndex], 14u,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, {{m_State->m_TraceGeometryData.GetNativeBuffer(), 0,
            m_State->m_TraceGeometryData.GetBufferSize()}});
    descManager->WriteBufferDescriptor(
        m_State->m_RayTracingDescriptorSets[descriptorIndex],
        PassBinding::BUFFER_3,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        geometry.vertexBindings);
    descManager->WriteBufferDescriptor(
        m_State->m_RayTracingDescriptorSets[descriptorIndex],
        PassBinding::BUFFER_4,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        geometry.indexBindings);

    descManager->WriteBufferDescriptor(
        m_State->m_RayTracingDescriptorSets[descriptorIndex],
        PassBinding::BUFFER_5,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        {{
            m_State->m_BLASInstanceBuffer.GetNativeBuffer(),
            0,
            m_State->m_BLASInstanceBuffer.GetBufferSize()
        }});

    descManager->WriteBufferDescriptor(
        m_State->m_RayTracingDescriptorSets[descriptorIndex],
        PassBinding::BUFFER_7,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        {{
            m_State->m_TLASInstanceMaterialBuffer.GetNativeBuffer(),
            0,
            m_State->m_TLASInstanceMaterialBuffer.GetBufferSize()
        }});
    descManager->WriteBufferDescriptor(
        m_State->m_RayTracingDescriptorSets[descriptorIndex],
        PassBinding::BUFFER_8,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        {{
            m_State->m_ProbeScratch.hitAlbedoRoughnessResult.GetNativeBuffer(),
            0,
            m_State->m_ProbeScratch.hitAlbedoRoughnessResult.GetBufferSize()
        }});
    descManager->WriteBufferDescriptor(
        m_State->m_RayTracingDescriptorSets[descriptorIndex],
        9u,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        {{
            region.probeStateBuffer.GetNativeBuffer(),
            0,
            region.probeStateBuffer.GetBufferSize()
        }});
	descManager->WriteBufferDescriptor(
		m_State->m_RayTracingDescriptorSets[descriptorIndex],
		10u,
		VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
		{{
			m_State->m_TLASInstanceGIEmissionBuffer.GetNativeBuffer(),
			0,
			m_State->m_TLASInstanceGIEmissionBuffer.GetBufferSize()
		}});
	descManager->WriteBufferDescriptor(
		m_State->m_RayTracingDescriptorSets[descriptorIndex],
		11u,
		VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
		{{
			m_State->m_ProbeScratch.hitEmissionResult.GetNativeBuffer(),
			0,
			m_State->m_ProbeScratch.hitEmissionResult.GetBufferSize()
		}});
    descManager->WriteBufferDescriptor(m_State->m_RayTracingDescriptorSets[descriptorIndex], 12u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        {{ region.workBuffer.GetNativeBuffer(), 0, region.workBuffer.GetBufferSize() }});
    descManager->WriteBufferDescriptor(m_State->m_RayTracingDescriptorSets[descriptorIndex], 13u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        ProbeLayoutDescriptors(m_State->m_ProbeLayoutBuffer));
    descManager->WriteAccelerationStructureDescriptor(
        m_State->m_RayTracingDescriptorSets[descriptorIndex],
        RT_BINDING_TLAS,
        tlas);
    descManager->WriteImageDescriptor(
        m_State->m_RayTracingDescriptorSets[descriptorIndex],
        PassBinding::UAV_IMAGE_0,
        VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
        {{
            region.rayTracingResult->GetImage().GetSampler(),
            region.rayTracingResult->GetImage().GetImageView(),
            VK_IMAGE_LAYOUT_GENERAL
        }});

    descManager->CommitDescriptorUpdates();
    return true;
}

const VansGraphics::VansVKBuffer* VansGraphics::VansRayTracing::GetGIRegionPreviousProbeStateBuffer(uint32_t regionIndex) const
{
    return regionIndex < m_State->m_GIRegions.size() ? &m_State->m_GIRegions[regionIndex].previousProbeStateBuffer : nullptr;
}

uint64_t VansGraphics::VansRayTracing::CopyPublishedProbeStateHistory(VansVKCommandBuffer& command)
{
    uint64_t bytes = 0;
    for (auto& region : m_State->m_GIRegions)
    {
        if (!region.samplingStatePendingHistory) continue;
        const VkDeviceSize size = region.samplingProbeStateBuffer.GetBufferSize();
        command.CopyBuffer(region.samplingProbeStateBuffer.GetNativeBuffer(), region.previousProbeStateBuffer.GetNativeBuffer(),
            0, 0, size);
        bytes += size;
        region.samplingStatePendingHistory = false;
    }
    return bytes;
}

bool VansGraphics::VansRayTracing::DispatchScreenProbeNearTrace(VansVKDevice& device, VansVKCommandBuffer& command,
    VansScene& scene, VansComputeShader& shader, VkDescriptorSetLayout cacheLayout, VkDescriptorSet cacheSet,
    uint32_t width, uint32_t height, uint32_t preparedSurface)
{
    const float distance = m_State->settings.screenProbeHardwareTraceDistance;
    if (distance <= 0.0f || !IsReady() || !m_State->hasHardwareGeometry || !m_State->world ||
        m_State->m_GIRegions.empty() || !BindRayTracingData(&device, &scene, 0u))
        return false;

    VANS_GPU_SCOPE_LANE(command.GetVKCommandBuffer(), GIProfileScope(GICostStage::ScreenNearTrace),
        device.IsAsyncComputeEnabled()?Vans::VansGpuQueueLane::Compute:Vans::VansGpuQueueLane::Graphics);
    BindGIPointLightData(0u);
    VkMemoryBarrier accelerationReady{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    accelerationReady.srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
    accelerationReady.dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR;
    command.PipelineBarrier(VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, {accelerationReady});
    const auto& limits = m_State->m_GIRegions.front().constants.lightingParams;
    const struct { uint32_t prepared; float distance, indirectLimit, probeLimit; }
        push{preparedSurface, distance, limits.x, limits.y};
    const auto traceIndex = device.GetFrameResourceSlot() * m_State->m_GIRegions.size();
    command.EnsureComputeShader(shader, {scene.GetGlobalDescriptorSetLayout(), cacheLayout,
        m_State->m_RayTracingSetLayout, m_State->m_GISamplePositionLightSetLayout, m_State->world->Layout()});
    command.DispatchCompute(shader, width, height, 1u, {scene.GetGlobalDescriptorSet(), cacheSet,
        m_State->m_RayTracingDescriptorSets[traceIndex], m_State->m_GISamplePositionLightDescriptorSets[0],
        m_State->world->Descriptor()}, &push, sizeof(push));
    return true;
}

bool VansGraphics::VansRayTracing::DispatchReceiverVisibility(VansVKDevice* device, VansVKCommandBuffer& command,
    VansScene* scene, VkDescriptorSetLayout layout, VkDescriptorSet descriptor, VansGIReceiverFrameWork& work)
{
    if (!IsReady() || m_State->m_GIRegions.empty()) return false;
    if(m_State->hasHardwareGeometry)
    {
        VANS_GPU_SCOPE_LANE(command.GetVKCommandBuffer(), GIProfileScope(GICostStage::ReceiverHardware),
            device->IsAsyncComputeEnabled()?Vans::VansGpuQueueLane::Compute:Vans::VansGpuQueueLane::Graphics);
    if (!m_State->m_ReceiverVisibilityShader)
        m_State->m_ReceiverVisibilityShader = VansShaderManager::Get().FindRayTracingShader("GIReceiverVisibilityTrace");
    if (!m_State->m_ReceiverVisibilityShader) return false;
    auto* pipeline = m_State->m_ReceiverVisibilityShader->GetRayTracingPipeline(device, {m_State->m_RayTracingSetLayout, layout});
    if (!pipeline) return false;
    if (!BindRayTracingData(device, scene, 0u)) return false;
    command.BindRayTracingPipeline(*pipeline);
    command.BindRayTracingDescriptorSets(*pipeline, 0u, {m_State->m_RayTracingDescriptorSets[device->GetFrameResourceSlot()*m_State->m_GIRegions.size()], descriptor});
    command.TraceRays(*pipeline, VansGIReceiverVisibility::RayBudget, 1u, 1u);
    work.visibilityHardwareInvocations += VansGIReceiverVisibility::RayBudget;
    }
    if(m_State->world)
    {
        VANS_GPU_SCOPE_LANE(command.GetVKCommandBuffer(), GIProfileScope(GICostStage::ReceiverWorld),
            device->IsAsyncComputeEnabled()?Vans::VansGpuQueueLane::Compute:Vans::VansGpuQueueLane::Graphics);
        VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};ready.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;ready.dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
        command.PipelineBarrier(VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,{ready});
        auto& shader=m_State->world->Visibility();
        command.EnsureComputeShader(shader,{scene->GetGlobalDescriptorSetLayout(),layout,m_State->world->Layout()});
        command.DispatchCompute(shader,VansGIReceiverVisibility::RayBudget/64u,1u,1u,{scene->GetGlobalDescriptorSet(),descriptor,m_State->world->Descriptor()});
        work.visibilityWorldInvocations += VansGIReceiverVisibility::RayBudget;
        command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,{ready});
    }
    return true;
}

bool VansGraphics::VansRayTracing::DispatchReceiverBias(VansVKDevice* device, VansVKCommandBuffer& command,
    VansScene* scene, VkDescriptorSetLayout layout, VkDescriptorSet descriptor, uint32_t width, uint32_t height,
    VansGIReceiverFrameWork& work)
{
    if (!IsReady() || m_State->m_GIRegions.empty()) return false;
    if(m_State->hasHardwareGeometry)
    {
    if (!m_State->m_ReceiverBiasShader)
        m_State->m_ReceiverBiasShader = VansShaderManager::Get().FindRayTracingShader("GIReceiverBias");
    if (!m_State->m_ReceiverBiasShader) return false;
    auto* pipeline = m_State->m_ReceiverBiasShader->GetRayTracingPipeline(device, {m_State->m_RayTracingSetLayout, layout});
    if (!pipeline) return false;
    if (!BindRayTracingData(device, scene, 0u)) return false;
    // 只有硬件 TraceRays 读取 TLAS，世界体素 Compute 分支不需要 AS 访问屏障。
    VkMemoryBarrier geometryReady{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    geometryReady.srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
    geometryReady.dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR;
    command.PipelineBarrier(VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
        VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR, {geometryReady});
    command.BindRayTracingPipeline(*pipeline);
    command.BindRayTracingDescriptorSets(*pipeline, 0u, {m_State->m_RayTracingDescriptorSets[device->GetFrameResourceSlot()*m_State->m_GIRegions.size()], descriptor});
    command.TraceRays(*pipeline, width, height, 1u);
    work.biasHardwareInvocations += uint64_t(width) * height;
    }
    if(m_State->world)
    {
        VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};ready.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;ready.dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
        command.PipelineBarrier(VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,{ready});
        auto& shader=m_State->world->Bias();
        command.EnsureComputeShader(shader,{scene->GetGlobalDescriptorSetLayout(),layout,m_State->world->Layout()});
        command.DispatchCompute(shader,(width+7u)/8u,(height+7u)/8u,1u,{scene->GetGlobalDescriptorSet(),descriptor,m_State->world->Descriptor()});
        work.biasWorldInvocations += uint64_t(width) * height;
        command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,{ready});
    }
    return true;
}
