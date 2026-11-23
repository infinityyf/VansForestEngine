#include "VansVKDevice.h"
#include "../../../../EngineAssets/Shaders/Common/SSRResolution.h"
#include "../../../../EngineAssets/Shaders/SSGI/SSGIReconstructSplitPolicy.h"

#include "VansVKDescriptorManager.h"

#include "VansRenderPass.h"

#include "../VansScene.h"
#include "../VansCamera.h"
#include "../VansTemporalProjection.h"
#include "../AtmosphereCore/VansAtmosphereSystem.h"

#include "../VansPostProcessProfile.h"
#include "../VansRenderBootstrapSettings.h"
#include "../../Util/VansProfiler.h"
#include "../GICore/VansGIFrameCost.h"


#include "../../../../EngineAssets/Shaders/TileLight/TileLightBuildShared.h"
#include <algorithm>

#include <cstddef>
#include <limits>

#include <cmath>
#include <cstdlib>
#include <stdexcept>
#include "../VansShaderManager.h"
#include "../../Util/VansLog.h"

namespace VansGraphics

{

	namespace
	{
		void RecordShaderWriteToReadMemoryDependency(
			VansVKCommandBuffer& commandBuffer,
			VkPipelineStageFlags srcStageMask,
			VkPipelineStageFlags dstStageMask)
		{
			VkMemoryBarrier memoryBarrier = {};
			memoryBarrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
			memoryBarrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
			memoryBarrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

			commandBuffer.PipelineBarrier(srcStageMask, dstStageMask, { memoryBarrier });
		}
	}

	void VansVKDevice::UploadSSGIParams(const VansGISettings& settings)
	{
		if (m_Scene == nullptr)
			return;

		VansMaterialManager* manager = m_Scene->GetMaterialManager();
		if (manager == nullptr || manager->m_SSGI.params.GetNativeBuffer() == VK_NULL_HANDLE)
			return;

		VansSSGIParameters data = BuildSSGIParameters(
			settings, m_RenderWidth, m_RenderHeight);
        // 以实际发布的资源为准；无几何时作者配置不代表存在可采样探针。
        data.regionInfo.x = float(rayTracingContext.GetGIRegionCount());
        data.regionInfo.w = rayTracingContext.UsesSparseGI() ? 1.0f : 0.0f;
        if (rayTracingContext.IsReady())
        {
            for (uint32_t index = 0; index < rayTracingContext.GetGIRegionCount(); ++index)
            {
                if(settings.mode==VansGIMode::FixedWorldDDGI)
                {
                    // Bias tracing also consumes these bounds directly. Never
                    // substitute removed authoring regions or a zero-size box.
                    const auto& region=*rayTracingContext.GetGIRegionResolved(index);
                    auto& destination=data.regions[index];
                    destination.volumeMin=glm::vec4(region.volumeMin,0.f);
                    destination.volumeSizeAndBias=glm::vec4(region.volumeSize,region.normalBias);
                    destination.traceParams=glm::vec4(region.trace.maxDistance,0.75f,region.volumeFadeDistance,0.f);
                    destination.gridDimensionsAndPriority=glm::vec4(glm::vec3(region.gridDimensions),region.priority);
                }
                const uint32_t count = std::max(1u, rayTracingContext.GetGIRegionPhysicalProbeCount(index));
                const uint32_t columns = uint32_t(std::ceil(std::sqrt(float(count))));
                data.regions[index].volumeMin.w = float(columns);
                data.regions[index].traceParams.w = float((count + columns - 1u) / columns);
            }
        }
		manager->m_SSGI.params.SetBufferData(&data, 0, sizeof(data));
	}

    void VansVKDevice::UpdateSSGI(VansRenderPassManager* renderPassManager, VansVKCommandBuffer& computeCmd)
    {
        VansMaterialManager* manager=m_Scene->GetMaterialManager();
        const uint32_t slot=GetFrameResourceSlot();
        if(!manager || manager->m_SSGI.sets.size()<=slot)return;
        auto& ssgi=manager->m_SSGI;
        auto* raw=manager->GetRuntimeRenderTexture(VansVKSSGI::TextureResult);
        if(!raw)return;
        const auto globalLayout=m_Scene->GetGlobalDescriptorSetLayout();
        const auto globalSet=m_Scene->GetGlobalDescriptorSet();
        if(ssgi.directional && !ssgi.partitioned)
        {
            auto* current=manager->GetRuntimeRenderTexture(ssgi.ProbeHistoryTexture(ssgi.history.WriteIndex()));
            auto* descriptors=VansVKDescriptorManager::GetInstance();
            descriptors->BeginDescriptorUpdate();
            descriptors->WriteImageDescriptor(ssgi.sets[slot],SSGI_BINDING_PROBE_CACHE_RADIANCE,
                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,{{current->GetImage().GetSampler(),current->GetImage().GetImageView(),VK_IMAGE_LAYOUT_GENERAL}});
            descriptors->CommitDescriptorUpdates();
        }
        // 分区两阶段复用同一网格，mask 大小与实际 raw extent 必须一致。
        const uint32_t groupSizeX=ssgi.partitioned?VansVKSSGI::DirectionalTileSize:8u;
        const uint32_t groupSizeY=8u;
        const uint32_t pixelShiftX=ssgi.partitioned?groupSizeX/2u:0u;
        const uint32_t groupsX=(raw->GetWidth()+pixelShiftX+groupSizeX-1u)/groupSizeX;
        const uint32_t groupsY=(raw->GetHeight()+groupSizeY-1u)/groupSizeY;
        if(ssgi.splitReconstruction && (ssgi.splitReconstructGroups!=glm::uvec2(groupsX,groupsY) ||
            !ssgi.splitFallbackMasks[slot].GetNativeBuffer()))throw std::logic_error("Split SSGI mask grid mismatch");
        if(ssgi.splitValidationEnabled)
        {
            auto* reference=manager->GetRuntimeRenderTexture(VansVKSSGI::TextureSplitReferenceRaw);
            if(!reference || ssgi.splitReferenceSets.size()<=slot)throw std::logic_error("Split SSGI reference resources unavailable");
            auto* descriptors=VansVKDescriptorManager::GetInstance();
            descriptors->BeginDescriptorUpdate();
            const auto target=ssgi.splitReferenceSets[slot];
            const uint32_t scalarBindings[]={SSGI_BINDING_NORMAL,SSGI_BINDING_DEPTH,SSGI_BINDING_COLOR,
                SSGI_BINDING_POSITION,SSGI_BINDING_SKY_DIFFUSE,SSGI_BINDING_INFO_UBO,SSGI_BINDING_HIZ_DEPTH,
                SSGI_BINDING_MATERIAL,SSGI_BINDING_PROBE_CACHE_RADIANCE,SSGI_BINDING_PROBE_CACHE_SURFACE,25u,26u,27u,28u,37u,38u};
            for(uint32_t binding:scalarBindings)descriptors->CopyDescriptor(target,binding,ssgi.sets[slot],binding,1u);
            descriptors->CopyDescriptor(target,40u,ssgi.sets[slot],40u,2u);
            const uint32_t regionBindings[]={SSGI_BINDING_GI_IRRADIANCE,SSGI_BINDING_GI_VISIBILITY,SSGI_BINDING_GI_PROBE_STATE,31u,36u};
            for(uint32_t binding:regionBindings)descriptors->CopyDescriptor(target,binding,ssgi.sets[slot],binding,kGIMaximumRegionCount);
            descriptors->WriteImageDescriptor(target,SSGI_BINDING_RESULT,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                {{VK_NULL_HANDLE,reference->GetImage().GetImageView(),VK_IMAGE_LAYOUT_GENERAL}});
            const auto& stats=ssgi.splitReferenceStats[slot];
            descriptors->WriteBufferDescriptor(target,35u,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,{{stats.GetNativeBuffer(),0,stats.GetBufferSize()}});
            descriptors->CommitDescriptorUpdates();
            VkMemoryBarrier beforeClear{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            beforeClear.srcAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
            beforeClear.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
            computeCmd.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,{beforeClear});
            VkClearColorValue sentinel{};
            for(float& value:sentinel.float32)value=std::numeric_limits<float>::quiet_NaN();
            computeCmd.ClearColorImage(raw->GetImage(),VK_IMAGE_LAYOUT_GENERAL,sentinel);
            computeCmd.ClearColorImage(reference->GetImage(),VK_IMAGE_LAYOUT_GENERAL,sentinel);
            VkMemoryBarrier referenceReady{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            referenceReady.srcAccessMask=VK_ACCESS_HOST_WRITE_BIT|VK_ACCESS_TRANSFER_WRITE_BIT;
            referenceReady.dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
            computeCmd.PipelineBarrier(VK_PIPELINE_STAGE_HOST_BIT|VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,{referenceReady});
        }
        // 记录最后可能写 raw 的帧；取消/未退役输入必须使后续数值捕获拒绝配对。
        ssgi.reconstructionRecordedFrame=GetFrameRecordingSerial();ssgi.reconstructionRecordedSlot=slot;
        auto& recorded=m_RecordedGIConsumerWork.ssgi;
        recorded.splitReconstruction=ssgi.splitReconstruction;recorded.splitValidationEnabled=ssgi.splitValidationEnabled;
        recorded.reconstructionFrameSlot=slot;recorded.reconstructionClipPlanes={m_CurrentRenderView.nearClip,m_CurrentRenderView.farClip};
        computeCmd.EnsureComputeShader(*ssgi.shader,{globalLayout,ssgi.layout});
        const bool directPartition=ssgi.partitioned && !ssgi.splitReconstruction;
        const uint32_t weightSlot=rayTracingContext.HasRecordedUniformProbeSurface(GetFrameRecordingSerial())?
            ssgi.history.WriteIndex()+1u:0u;
        computeCmd.DispatchCompute(*ssgi.shader,groupsX,groupsY,1,{globalSet,ssgi.sets[slot]},
            directPartition?&weightSlot:nullptr,directPartition?sizeof(weightSlot):0u);
        if(ssgi.splitReconstruction)
        {
            VkMemoryBarrier screenReady{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            screenReady.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;
            screenReady.dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
            computeCmd.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,{screenReady});
            computeCmd.EnsureComputeShader(*ssgi.worldFallbackShader,{globalLayout,ssgi.layout});
            computeCmd.DispatchCompute(*ssgi.worldFallbackShader,groupsX,groupsY,1,{globalSet,ssgi.sets[slot]});
        }
        if(ssgi.splitValidationEnabled)
        {
            computeCmd.EnsureComputeShader(*ssgi.referenceReconstructShader,{globalLayout,ssgi.layout});
            const uint32_t noPreparedWeights=0;
            computeCmd.DispatchCompute(*ssgi.referenceReconstructShader,groupsX,groupsY,1,
                {globalSet,ssgi.splitReferenceSets[slot]},&noPreparedWeights,sizeof(noPreparedWeights));
            VkMemoryBarrier compareReady{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            compareReady.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;
            compareReady.dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
            computeCmd.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,{compareReady});
            computeCmd.EnsureComputeShader(*ssgi.reconstructCompareShader,{ssgi.reconstructCompareLayout});
            computeCmd.DispatchCompute(*ssgi.reconstructCompareShader,(raw->GetWidth()+15u)/16u,(raw->GetHeight()+7u)/8u,1,
                {ssgi.reconstructCompareSets[slot]});
        }
        recorded.reconstructedPixels+=uint64_t(raw->GetWidth())*raw->GetHeight();
    }

	void VansVKDevice::UpdateSSGIProbeCache(
		VansRenderPassManager* renderPassManager,
		VansVKCommandBuffer& computeCmd)
	{
		VansMaterialManager* manager = m_Scene->GetMaterialManager();
		if (manager == nullptr || manager->m_SSGI.probeCacheShader == nullptr ||
			manager->m_SSGI.probeCacheSets.size() <
				2u * VansCommandRecordingConfig::MaximumFramesInFlight)
		{
			return;
		}

		VansTexture* output = manager->GetRuntimeRenderTexture(
			VansVKSSGI::TextureProbeCacheRadiance);
		if (output == nullptr)
			return;

        const auto& ssgi=manager->m_SSGI;
        const auto cacheSet=ssgi.probeCacheSets[2u*GetFrameResourceSlot()+ssgi.history.WriteIndex()];
        const uint32_t preparedSurface=rayTracingContext.HasRecordedUniformProbeSurface(GetFrameRecordingSerial())?1u:0u;
        if(ssgi.nearTraceShader && rayTracingContext.DispatchScreenProbeNearTrace(*this,computeCmd,*m_Scene,
            *ssgi.nearTraceShader,ssgi.probeCacheLayout,cacheSet,output->GetWidth(),output->GetHeight(),
            preparedSurface))
        {
            m_RecordedGIConsumerWork.ssgi.cacheTexels+=uint64_t(output->GetWidth())*output->GetHeight();
            return;
        }
		computeCmd.EnsureComputeShader(
			*manager->m_SSGI.probeCacheShader,
			{ m_Scene->GetGlobalDescriptorSetLayout(), manager->m_SSGI.probeCacheLayout });
		computeCmd.DispatchCompute(
			*manager->m_SSGI.probeCacheShader,
			manager->m_SSGI.directional?output->GetWidth():(output->GetWidth() + 7u) / 8u,
			manager->m_SSGI.directional?output->GetHeight():(output->GetHeight() + 7u) / 8u,
			1,
			{ m_Scene->GetGlobalDescriptorSet(),
				cacheSet },
            manager->m_SSGI.partitioned?&preparedSurface:nullptr,manager->m_SSGI.partitioned?sizeof(preparedSurface):0u);
        m_RecordedGIConsumerWork.ssgi.cacheTexels += uint64_t(output->GetWidth()) * output->GetHeight();

	}


	void VansVKDevice::TemporalFilterSSGI(VansRenderPassManager* renderPassManager, VansVKCommandBuffer& computeCmd)

	{

		VansMaterialManager* manager = m_Scene->GetMaterialManager();

		uint32_t writeIdx = manager->m_SSGI.history.WriteIndex();





		computeCmd.EnsureComputeShader(*manager->m_SSGI.temporalShader, { m_Scene->GetGlobalDescriptorSetLayout(), manager->m_SSGI.temporalLayout });

		computeCmd.DispatchCompute(*manager->m_SSGI.temporalShader, (m_RenderWidth + 7) / 8, (m_RenderHeight + 7) / 8, 1,
			{ m_Scene->GetGlobalDescriptorSet(), manager->m_SSGI.temporalSets[2u * GetFrameResourceSlot() + writeIdx] });
        m_RecordedGIConsumerWork.ssgi.temporalPixels += uint64_t(m_RenderWidth) * m_RenderHeight;

	}










    void VansVKDevice::UpdateGIReceiverDescriptorSet()
    {
        auto* passes = VansRenderPassManager::GetInstance();
        auto* manager = m_Scene ? m_Scene->GetMaterialManager() : nullptr;
        const auto selection = GetCurrentFrameResourceSelection();
        const uint32_t slot = selection.frameSlot, target = selection.gbufferTargetSlot;
        if (!passes || !manager || slot >= m_GIReceiverDescSetGeneration.size() ||
            target >= passes->GetGBufferFrameTargetCount())
            throw std::logic_error("GI receiver descriptor frame selection is unavailable");
        auto& receiver = manager->m_GIReceiverVisibility;
        const auto writeBuffer = receiver.WriteBuffer().GetNativeBuffer();
        if (IsFeatureDescriptorCurrent(m_GIReceiverDescSetGeneration[slot]) &&
            m_GIReceiverGBufferTargetSlot[slot] == target && m_GIReceiverWriteBuffer[slot] == writeBuffer) return;
        const auto gi = rayTracingContext.BuildGIConsumerDescriptors();
        auto* historyA = manager->GetRuntimeRenderTexture(VansVKSSGI::TextureSurfaceHistoryA);
        auto* historyB = manager->GetRuntimeRenderTexture(VansVKSSGI::TextureSurfaceHistoryB);
        if (receiver.sets.size() <= slot || !gi || !historyA || !historyB)
            throw std::logic_error("GI receiver descriptors are unavailable");
        const VkDescriptorSet set = receiver.sets[slot];
        auto* descriptors = VansVKDescriptorManager::GetInstance();
        descriptors->BeginDescriptorUpdate();
        VansVKImage* images[] = {&passes->GetGbuffer2(target), &passes->GetNormal(target),
            &passes->GetGbuffer1(target), &passes->GetMotionVector(target)};
        for (uint32_t index = 0; index < 4; ++index)
            descriptors->WriteImageDescriptor(set, index, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                {{images[index]->GetSampler(), images[index]->GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}});
        descriptors->WriteImageDescriptor(set, 16u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            {{historyA->GetImage().GetSampler(), historyA->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL},
             {historyB->GetImage().GetSampler(), historyB->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL}});
        descriptors->WriteBufferDescriptor(set, 4u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
            {{manager->m_SSGI.params.GetNativeBuffer(), 0, manager->m_SSGI.params.GetBufferSize()}});
        descriptors->WriteBufferDescriptor(set, 6u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, {gi->layout});
        descriptors->WriteBufferDescriptor(set, 7u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, gi->probeState);
        descriptors->WriteBufferDescriptor(set, 8u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, gi->previousProbeState);
        const auto bindBuffer = [&](uint32_t binding, const VansVKBuffer& buffer)
        {
            descriptors->WriteBufferDescriptor(set, binding, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                {{buffer.GetNativeBuffer(), 0, buffer.GetBufferSize()}});
        };
        bindBuffer(9u, receiver.PublishedBuffer()); bindBuffer(10u, receiver.WriteBuffer());
        bindBuffer(11u, receiver.work); bindBuffer(12u, receiver.anchors); bindBuffer(15u, receiver.bias);
        descriptors->CommitDescriptorUpdates();
        m_GIReceiverGBufferTargetSlot[slot] = target;
        m_GIReceiverWriteBuffer[slot] = writeBuffer;
        MarkFeatureDescriptorCurrent(m_GIReceiverDescSetGeneration[slot]);
    }

	void VansVKDevice::UpdateGIDataDescriptorSets(VansRenderPassManager* renderPassManager)

	{
		const VansFrameResourceSelection frameResources = GetCurrentFrameResourceSelection();
		const uint32_t frameSlot = frameResources.frameSlot;
		const uint32_t gbufferTargetSlot = frameResources.gbufferTargetSlot;
		if (frameSlot >= m_GIDataDescSetGeneration.size() ||
			renderPassManager == nullptr ||
			gbufferTargetSlot >= renderPassManager->GetGBufferFrameTargetCount())
			return;
		VansMaterialManager* manager = m_Scene->GetMaterialManager();
		if (manager == nullptr || manager->m_SkyLighting.DiffuseIrradiance() == nullptr)
			return;
		const auto receiverWriteBuffer = manager->m_GIReceiverVisibility.WriteBuffer().GetNativeBuffer();
		// Only the retired frame slot may be rewritten. A target change refreshes
		// every SSGI reader in this slot before it records GPU commands.
		if (IsFeatureDescriptorCurrent(m_GIDataDescSetGeneration[frameSlot]) &&
			m_GIDataGBufferTargetSlot[frameSlot] == gbufferTargetSlot &&
			m_GIDataReceiverWriteBuffer[frameSlot] == receiverWriteBuffer)
			return;
		const bool resetReceiverHistory = std::none_of(
			m_GIDataDescSetGeneration.begin(), m_GIDataDescSetGeneration.end(),
			[this](uint64_t generation) { return IsFeatureDescriptorCurrent(generation); });

		VansVKImage& skyDiffuse = manager->m_SkyLighting.DiffuseIrradiance()->GetImage();
        auto& ssgiSky=manager->m_SSGI.directional?manager->m_SkyLighting.Radiance()->GetImage():skyDiffuse;



		auto getRuntimeTexture = [manager](const char* key)

			{

				return manager->GetRuntimeRenderTexture(key);

		};


		VansTexture* ssgiResult = getRuntimeTexture(VansVKSSGI::TextureResult);

		const auto giDescriptors = rayTracingContext.BuildGIConsumerDescriptors();
		VansTexture* hzbResult = getRuntimeTexture(VansMaterialManager::RT_HZB_RESULT);

		VansTexture* ssgiTemporalA = getRuntimeTexture(VansVKSSGI::TextureTemporalA);

		VansTexture* ssgiTemporalB = getRuntimeTexture(VansVKSSGI::TextureTemporalB);

		VansTexture* ssgiMomentsA = getRuntimeTexture(VansVKSSGI::TextureMomentsA);

		VansTexture* ssgiMomentsB = getRuntimeTexture(VansVKSSGI::TextureMomentsB);

		VansTexture* ssgiSurfaceHistoryA = getRuntimeTexture(VansVKSSGI::TextureSurfaceHistoryA);

		VansTexture* ssgiSurfaceHistoryB = getRuntimeTexture(VansVKSSGI::TextureSurfaceHistoryB);

		VansTexture* ssgiFilterResult = getRuntimeTexture(VansVKSSGI::TextureFilterResult);
		VansTexture* ssgiProbeCacheRadiance = getRuntimeTexture(
			manager->m_SSGI.partitioned?VansVKSSGI::TexturePartitionRadiance:VansVKSSGI::TextureProbeCacheRadiance);
		VansTexture* ssgiProbeCacheSurface = getRuntimeTexture(
			VansVKSSGI::TextureProbeCacheSurface);



		if (manager->m_SSGI.probeCacheSets.size() < 2u * VansCommandRecordingConfig::MaximumFramesInFlight ||
			manager->m_SSGI.temporalSets.size() < 2u * VansCommandRecordingConfig::MaximumFramesInFlight ||
			manager->m_SSGI.sets.size() != VansCommandRecordingConfig::MaximumFramesInFlight ||
			manager->m_GIReceiverVisibility.sets.size() != VansCommandRecordingConfig::MaximumFramesInFlight ||
            ssgiResult == nullptr || !giDescriptors || hzbResult == nullptr || ssgiTemporalA == nullptr || ssgiTemporalB == nullptr ||

			ssgiFilterResult == nullptr ||
			ssgiProbeCacheRadiance == nullptr || ssgiProbeCacheSurface == nullptr ||
			ssgiMomentsA == nullptr || ssgiMomentsB == nullptr ||
			ssgiSurfaceHistoryA == nullptr || ssgiSurfaceHistoryB == nullptr)

		{

			return;

		}
		const VkDescriptorSet ssgiSet = manager->m_SSGI.sets[frameSlot];



		VansVKDescriptorManager::GetInstance()->BeginDescriptorUpdate();

		VansVKDescriptorManager::GetInstance()->WriteBufferDescriptor(ssgiSet, PassBinding::CBUFFER_6, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, {

					{

						manager->m_SSGI.params.GetNativeBuffer(),

						0,

						manager->m_SSGI.params.GetBufferSize()

					}

				}, 0);



		auto& normal = renderPassManager->GetNormal(gbufferTargetSlot);

		auto& depth = renderPassManager->GetDepth(gbufferTargetSlot);

		auto& diffuseExitantRadianceHistory = renderPassManager->GetDiffuseExitantRadianceHistory();

		auto& positionGbuffer = renderPassManager->GetGbuffer2(gbufferTargetSlot);

		auto& materialGbuffer = renderPassManager->GetGbuffer1(gbufferTargetSlot);

		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(ssgiSet, PassBinding::TEXTURE_0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, {

					{

						normal.GetSampler(),

						normal.GetImageView(),

						VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL

					}

				}, 0);

		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(ssgiSet, PassBinding::TEXTURE_1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, {

					{

						depth.GetSampler(),

						depth.GetImageView(),

						VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL

					}

				}, 0);

		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(ssgiSet, PassBinding::TEXTURE_2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, {

					{

						diffuseExitantRadianceHistory.GetSampler(),

						diffuseExitantRadianceHistory.GetImageView(),

						VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL

					}

				}, 0);

		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(ssgiSet, PassBinding::TEXTURE_3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, {

					{

						positionGbuffer.GetSampler(),

						positionGbuffer.GetImageView(),

						VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL

					}

				}, 0);

		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(ssgiSet, PassBinding::TEXTURE_4, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, {

					{

						ssgiSky.GetSampler(),

						ssgiSky.GetImageView(),

						VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL

					}

				}, 0);



		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(ssgiSet, PassBinding::UAV_IMAGE_4, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, {

					{

						ssgiResult->GetImage().GetSampler(),

						ssgiResult->GetImage().GetImageView(),

						VK_IMAGE_LAYOUT_GENERAL

					}

				}, 0);



		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(ssgiSet, PassBinding::TEXTURE_10, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, {

					{

						hzbResult->GetImage().GetSampler(),

						hzbResult->GetImage().GetImageView(),

						VK_IMAGE_LAYOUT_GENERAL

					}

				}, 0);

		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(ssgiSet, PassBinding::TEXTURE_11, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, {

					{

						materialGbuffer.GetSampler(),

						materialGbuffer.GetImageView(),

						VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL

					}

				}, 0);

		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(
			ssgiSet,
			SSGI_BINDING_GI_IRRADIANCE,
			VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
			giDescriptors->irradiance,
			0);
		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(
			ssgiSet,
			SSGI_BINDING_GI_VISIBILITY,
			VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
			giDescriptors->visibility,
			0);
		VansVKDescriptorManager::GetInstance()->WriteBufferDescriptor(
			ssgiSet,
			SSGI_BINDING_GI_PROBE_STATE,
			VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
			giDescriptors->probeState,
			0);
		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(
			ssgiSet,
			SSGI_BINDING_PROBE_CACHE_RADIANCE,
			VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
			{{ ssgiProbeCacheRadiance->GetImage().GetSampler(), ssgiProbeCacheRadiance->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL }},
			0);
		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(
			ssgiSet,
			SSGI_BINDING_PROBE_CACHE_SURFACE,
			VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
			{{ ssgiProbeCacheSurface->GetImage().GetSampler(), ssgiProbeCacheSurface->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL }},
			0);

        VansVKDescriptorManager::GetInstance()->WriteBufferDescriptor(ssgiSet, 28u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
            {{manager->m_SSGI.temporalParams[frameSlot].GetNativeBuffer(), 0, manager->m_SSGI.temporalParams[frameSlot].GetBufferSize()}});
        auto& receiver = manager->m_GIReceiverVisibility;
        auto* descriptorManager = VansVKDescriptorManager::GetInstance();
        if(manager->m_SSGI.directional)
        {
            const auto& stats=manager->m_SSGI.directionalStats[frameSlot];
            if(manager->m_SSGI.partitioned)
                descriptorManager->WriteImageDescriptor(ssgiSet,40u,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                    {{ssgiSurfaceHistoryA->GetImage().GetSampler(),ssgiSurfaceHistoryA->GetImage().GetImageView(),VK_IMAGE_LAYOUT_GENERAL},
                     {ssgiSurfaceHistoryB->GetImage().GetSampler(),ssgiSurfaceHistoryB->GetImage().GetImageView(),VK_IMAGE_LAYOUT_GENERAL}});
            if(manager->m_SSGI.partitioned)for(uint32_t i=0;i<2;++i)
            {
                auto* texture=manager->GetRuntimeRenderTexture(i==0?VansVKSSGI::TexturePartitionRadiance:VansVKSSGI::TexturePartitionLeaves);
                descriptorManager->WriteImageDescriptor(ssgiSet,37u+i,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                    {{i==0?texture->GetImage().GetSampler():manager->m_SSGI.directionalIdentitySampler,
                        texture->GetImage().GetImageView(),VK_IMAGE_LAYOUT_GENERAL}});
                for(uint32_t write=0;write<2;++write)
                    descriptorManager->WriteImageDescriptor(manager->m_SSGI.probeCacheSets[2u*frameSlot+write],37u+i,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                        {{texture->GetImage().GetSampler(),texture->GetImage().GetImageView(),VK_IMAGE_LAYOUT_GENERAL}});
            }
            const VkDescriptorBufferInfo statsInfo{stats.GetNativeBuffer(),0,stats.GetBufferSize()};
            for(VkDescriptorSet set:{ssgiSet,manager->m_SSGI.probeCacheSets[2u*frameSlot],manager->m_SSGI.probeCacheSets[2u*frameSlot+1u]})
            {
                descriptorManager->WriteImageDescriptor(set,31u,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,giDescriptors->radiance);
                descriptorManager->WriteBufferDescriptor(set,35u,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,{statsInfo});
                descriptorManager->WriteBufferDescriptor(set,36u,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,giDescriptors->scheduleControls);
            }
        }
        const VkDescriptorBufferInfo receiverInfo{receiver.WriteBuffer().GetNativeBuffer(), 0, receiver.WriteBuffer().GetBufferSize()};
        descriptorManager->WriteBufferDescriptor(ssgiSet, 26u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, {receiverInfo});
        for (uint32_t historyWrite = 0u; historyWrite < 2u; ++historyWrite)
            descriptorManager->WriteBufferDescriptor(
                manager->m_SSGI.probeCacheSets[2u * frameSlot + historyWrite],
                24u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, {receiverInfo});
        const VkDescriptorBufferInfo biasInfo{receiver.bias.GetNativeBuffer(), 0, receiver.bias.GetBufferSize()};
        descriptorManager->WriteBufferDescriptor(ssgiSet, 27u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, {biasInfo});
        for (uint32_t historyWrite = 0u; historyWrite < 2u; ++historyWrite)
            descriptorManager->WriteBufferDescriptor(
                manager->m_SSGI.probeCacheSets[2u * frameSlot + historyWrite],
                30u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, {biasInfo});
        if (resetReceiverHistory)
            receiver.state.frame = 0; // Only a resource generation change resets GI history.

        VansVKDescriptorManager::GetInstance()->WriteBufferDescriptor(ssgiSet,
            25u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, {giDescriptors->layout});
		auto& motionVector = renderPassManager->GetMotionVector(gbufferTargetSlot);
		for (uint32_t setIndex = 2u * frameSlot; setIndex < 2u * (frameSlot + 1u); ++setIndex)
        {
			const uint32_t historyWrite = setIndex % 2u;
			const VkDescriptorSet probeCacheSet = manager->m_SSGI.probeCacheSets[setIndex];
            auto* cacheOutput=manager->GetRuntimeRenderTexture(manager->m_SSGI.ProbeHistoryTexture(historyWrite));
            if(manager->m_SSGI.directional)
            {
                auto* identity=manager->GetRuntimeRenderTexture(VansVKSSGI::IdentityTexture(historyWrite));
                auto* previousIdentity=manager->GetRuntimeRenderTexture(VansVKSSGI::IdentityTexture(historyWrite^1u));
                auto* previous=manager->GetRuntimeRenderTexture(manager->m_SSGI.ProbeHistoryTexture(historyWrite^1u));
                descriptorManager->WriteImageDescriptor(probeCacheSet,32u,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                    {{identity->GetImage().GetSampler(),identity->GetImage().GetImageView(),VK_IMAGE_LAYOUT_GENERAL}});
                descriptorManager->WriteImageDescriptor(probeCacheSet,33u,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                    {{manager->m_SSGI.directionalIdentitySampler,previousIdentity->GetImage().GetImageView(),VK_IMAGE_LAYOUT_GENERAL}});
                descriptorManager->WriteImageDescriptor(probeCacheSet,34u,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                    {{previous->GetImage().GetSampler(),previous->GetImage().GetImageView(),VK_IMAGE_LAYOUT_GENERAL}});
            }
            VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(
                probeCacheSet, SSGI_PROBE_CACHE_BINDING_NORMAL,
                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                {{ normal.GetSampler(), normal.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }}, 0);
            VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(
                probeCacheSet, SSGI_PROBE_CACHE_BINDING_DEPTH,
                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                {{ depth.GetSampler(), depth.GetImageView(), VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL }}, 0);
            VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(
                probeCacheSet, SSGI_PROBE_CACHE_BINDING_POSITION,
                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                {{ positionGbuffer.GetSampler(), positionGbuffer.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }}, 0);
            VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(
                probeCacheSet, SSGI_PROBE_CACHE_BINDING_MATERIAL,
                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                {{ materialGbuffer.GetSampler(), materialGbuffer.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }}, 0);
            VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(
                probeCacheSet, SSGI_PROBE_CACHE_BINDING_SKY_DIFFUSE,
                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                {{ ssgiSky.GetSampler(), ssgiSky.GetImageView(),
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }}, 0);
            VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(
                probeCacheSet, SSGI_PROBE_CACHE_BINDING_OUTPUT_RADIANCE,
                VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                {{ cacheOutput->GetImage().GetSampler(), cacheOutput->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL }}, 0);
            VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(
                probeCacheSet, SSGI_PROBE_CACHE_BINDING_OUTPUT_SURFACE,
                VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                {{ ssgiProbeCacheSurface->GetImage().GetSampler(), ssgiProbeCacheSurface->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL }}, 0);
            VansVKDescriptorManager::GetInstance()->WriteBufferDescriptor(
                probeCacheSet, SSGI_PROBE_CACHE_BINDING_INFO_UBO,
                VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                {{ manager->m_SSGI.params.GetNativeBuffer(), 0, manager->m_SSGI.params.GetBufferSize() }}, 0);
            VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(
                probeCacheSet, SSGI_PROBE_CACHE_BINDING_SCREEN_IRRADIANCE,
                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, giDescriptors->irradiance, 0);
            VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(
                probeCacheSet, SSGI_PROBE_CACHE_BINDING_GI_VISIBILITY,
                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, giDescriptors->visibility, 0);
            // New shader path indexes the eight state buffers through one native
            // descriptor array, removing an eight-way switch from every probe tap.
            VansVKDescriptorManager::GetInstance()->WriteBufferDescriptor(
                probeCacheSet,
                SSGI_PROBE_CACHE_BINDING_GI_PROBE_STATE,
                VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                giDescriptors->probeState,
                0);
            VansVKDescriptorManager::GetInstance()->WriteBufferDescriptor(probeCacheSet,
                20u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, {giDescriptors->layout});
            VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(
                probeCacheSet,
                SSGI_PROBE_CACHE_BINDING_COLOR,
                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                {{ diffuseExitantRadianceHistory.GetSampler(), diffuseExitantRadianceHistory.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }},
                0);
            VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(
                probeCacheSet,
                SSGI_PROBE_CACHE_BINDING_HIZ_DEPTH,
                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                {{ hzbResult->GetImage().GetSampler(), hzbResult->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL }},
                0);

            VansTexture* historySurface = historyWrite == 0u ? ssgiSurfaceHistoryB : ssgiSurfaceHistoryA;
            VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(probeCacheSet, SSGI_PROBE_CACHE_BINDING_HISTORY_SURFACE,
                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, {{historySurface->GetImage().GetSampler(), historySurface->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL}});
            VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(probeCacheSet, SSGI_PROBE_CACHE_BINDING_MOTION_VECTOR,
                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, {{motionVector.GetSampler(), motionVector.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}});
            VansVKDescriptorManager::GetInstance()->WriteBufferDescriptor(probeCacheSet, SSGI_PROBE_CACHE_BINDING_HISTORY_INFO,
				VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, {{manager->m_SSGI.temporalParams[frameSlot].GetNativeBuffer(), 0,
					manager->m_SSGI.temporalParams[frameSlot].GetBufferSize()}});
        }

		VansVKDescriptorManager::GetInstance()->CommitDescriptorUpdates();





		VansVKDescriptorManager::GetInstance()->BeginDescriptorUpdate();
		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(manager->m_SSGI.temporalSets[2u * frameSlot], SSGITemporalPassBinding::SSGI_TEMPORAL_BINDING_POSITION, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, { { positionGbuffer.GetSampler(), positionGbuffer.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } }, 0);

		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(manager->m_SSGI.temporalSets[2u * frameSlot], SSGITemporalPassBinding::SSGI_TEMPORAL_BINDING_MOTION_VECTOR, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, { { motionVector.GetSampler(), motionVector.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } }, 0);

		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(manager->m_SSGI.temporalSets[2u * frameSlot], SSGITemporalPassBinding::SSGI_TEMPORAL_BINDING_HISTORY_GI, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, { { ssgiTemporalB->GetImage().GetSampler(), ssgiTemporalB->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL } }, 0);

		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(manager->m_SSGI.temporalSets[2u * frameSlot], SSGITemporalPassBinding::SSGI_TEMPORAL_BINDING_CURRENT_GI, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, { { ssgiResult->GetImage().GetSampler(), ssgiResult->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL } }, 0);

		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(manager->m_SSGI.temporalSets[2u * frameSlot], SSGITemporalPassBinding::SSGI_TEMPORAL_BINDING_ACCUMULATED_GI, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, { { ssgiTemporalA->GetImage().GetSampler(), ssgiTemporalA->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL } }, 0);

		VansVKDescriptorManager::GetInstance()->WriteBufferDescriptor(manager->m_SSGI.temporalSets[2u * frameSlot], SSGITemporalPassBinding::SSGI_TEMPORAL_BINDING_INFO_UBO, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, { { manager->m_SSGI.temporalParams[frameSlot].GetNativeBuffer(), 0, manager->m_SSGI.temporalParams[frameSlot].GetBufferSize() } }, 0);
		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(manager->m_SSGI.temporalSets[2u * frameSlot], SSGITemporalPassBinding::SSGI_TEMPORAL_BINDING_HISTORY_MOMENTS, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, { { ssgiMomentsB->GetImage().GetSampler(), ssgiMomentsB->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL } }, 0);
		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(manager->m_SSGI.temporalSets[2u * frameSlot], SSGITemporalPassBinding::SSGI_TEMPORAL_BINDING_OUTPUT_MOMENTS, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, { { ssgiMomentsA->GetImage().GetSampler(), ssgiMomentsA->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL } }, 0);
		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(manager->m_SSGI.temporalSets[2u * frameSlot], SSGITemporalPassBinding::SSGI_TEMPORAL_BINDING_HISTORY_SURFACE, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, { { ssgiSurfaceHistoryB->GetImage().GetSampler(), ssgiSurfaceHistoryB->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL } }, 0);
		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(manager->m_SSGI.temporalSets[2u * frameSlot], SSGITemporalPassBinding::SSGI_TEMPORAL_BINDING_CURRENT_NORMAL, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, { { normal.GetSampler(), normal.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } }, 0);
		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(manager->m_SSGI.temporalSets[2u * frameSlot], SSGITemporalPassBinding::SSGI_TEMPORAL_BINDING_CURRENT_MATERIAL, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, { { materialGbuffer.GetSampler(), materialGbuffer.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } }, 0);
		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(manager->m_SSGI.temporalSets[2u * frameSlot], SSGITemporalPassBinding::SSGI_TEMPORAL_BINDING_OUTPUT_SURFACE, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, { { ssgiSurfaceHistoryA->GetImage().GetSampler(), ssgiSurfaceHistoryA->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL } }, 0);

		VansVKDescriptorManager::GetInstance()->CommitDescriptorUpdates();



		VansVKDescriptorManager::GetInstance()->BeginDescriptorUpdate();

		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(manager->m_SSGI.temporalSets[2u * frameSlot + 1u], SSGITemporalPassBinding::SSGI_TEMPORAL_BINDING_POSITION, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, { { positionGbuffer.GetSampler(), positionGbuffer.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } }, 0);

		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(manager->m_SSGI.temporalSets[2u * frameSlot + 1u], SSGITemporalPassBinding::SSGI_TEMPORAL_BINDING_MOTION_VECTOR, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, { { motionVector.GetSampler(), motionVector.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } }, 0);

		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(manager->m_SSGI.temporalSets[2u * frameSlot + 1u], SSGITemporalPassBinding::SSGI_TEMPORAL_BINDING_HISTORY_GI, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, { { ssgiTemporalA->GetImage().GetSampler(), ssgiTemporalA->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL } }, 0);

		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(manager->m_SSGI.temporalSets[2u * frameSlot + 1u], SSGITemporalPassBinding::SSGI_TEMPORAL_BINDING_CURRENT_GI, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, { { ssgiResult->GetImage().GetSampler(), ssgiResult->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL } }, 0);

		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(manager->m_SSGI.temporalSets[2u * frameSlot + 1u], SSGITemporalPassBinding::SSGI_TEMPORAL_BINDING_ACCUMULATED_GI, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, { { ssgiTemporalB->GetImage().GetSampler(), ssgiTemporalB->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL } }, 0);

		VansVKDescriptorManager::GetInstance()->WriteBufferDescriptor(manager->m_SSGI.temporalSets[2u * frameSlot + 1u], SSGITemporalPassBinding::SSGI_TEMPORAL_BINDING_INFO_UBO, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, { { manager->m_SSGI.temporalParams[frameSlot].GetNativeBuffer(), 0, manager->m_SSGI.temporalParams[frameSlot].GetBufferSize() } }, 0);
		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(manager->m_SSGI.temporalSets[2u * frameSlot + 1u], SSGITemporalPassBinding::SSGI_TEMPORAL_BINDING_HISTORY_MOMENTS, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, { { ssgiMomentsA->GetImage().GetSampler(), ssgiMomentsA->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL } }, 0);
		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(manager->m_SSGI.temporalSets[2u * frameSlot + 1u], SSGITemporalPassBinding::SSGI_TEMPORAL_BINDING_OUTPUT_MOMENTS, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, { { ssgiMomentsB->GetImage().GetSampler(), ssgiMomentsB->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL } }, 0);
		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(manager->m_SSGI.temporalSets[2u * frameSlot + 1u], SSGITemporalPassBinding::SSGI_TEMPORAL_BINDING_HISTORY_SURFACE, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, { { ssgiSurfaceHistoryA->GetImage().GetSampler(), ssgiSurfaceHistoryA->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL } }, 0);
		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(manager->m_SSGI.temporalSets[2u * frameSlot + 1u], SSGITemporalPassBinding::SSGI_TEMPORAL_BINDING_CURRENT_NORMAL, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, { { normal.GetSampler(), normal.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } }, 0);
		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(manager->m_SSGI.temporalSets[2u * frameSlot + 1u], SSGITemporalPassBinding::SSGI_TEMPORAL_BINDING_CURRENT_MATERIAL, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, { { materialGbuffer.GetSampler(), materialGbuffer.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } }, 0);
		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(manager->m_SSGI.temporalSets[2u * frameSlot + 1u], SSGITemporalPassBinding::SSGI_TEMPORAL_BINDING_OUTPUT_SURFACE, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, { { ssgiSurfaceHistoryB->GetImage().GetSampler(), ssgiSurfaceHistoryB->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL } }, 0);

		VansVKDescriptorManager::GetInstance()->CommitDescriptorUpdates();



		MarkFeatureDescriptorCurrent(m_GIDataDescSetGeneration[frameSlot]);
		m_GIDataGBufferTargetSlot[frameSlot] = gbufferTargetSlot;
		m_GIDataReceiverWriteBuffer[frameSlot] = receiverWriteBuffer;

	}



	void VansVKDevice::UpdateHIZSeedDescriptorSet(VansRenderPassManager* renderPassManager)

	{

		VansMaterialManager* manager = m_Scene->GetMaterialManager();



		if (IsFeatureDescriptorCurrent(m_HIZSeedDescSetGeneration))

			return;



		VansTexture* hzbResult = manager->GetRuntimeRenderTexture(VansMaterialManager::RT_HZB_RESULT);

		if (hzbResult == nullptr ||
			manager->m_HIZSeedDescriptorSets.size() != VansCommandRecordingConfig::MaximumFramesInFlight ||
			renderPassManager->GetGBufferFrameTargetCount() == 0)

			return;



		MarkFeatureDescriptorCurrent(m_HIZSeedDescSetGeneration);



		VansVKDescriptorManager::GetInstance()->BeginDescriptorUpdate();
		for (uint32_t slot = 0; slot < VansCommandRecordingConfig::MaximumFramesInFlight; ++slot)
		{
			const uint32_t targetSlot = std::min(slot, renderPassManager->GetGBufferFrameTargetCount() - 1);
			auto& position = renderPassManager->GetGbuffer2(targetSlot);
			const VkDescriptorSet set = manager->m_HIZSeedDescriptorSets[slot];
			VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(
				set, HIZ_SEED_BINDING_POSITION, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
				{{ position.GetSampler(), position.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }}, 0);
			VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(
				set, HIZ_SEED_BINDING_HIZ_MIP0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
				{{ hzbResult->GetImage().GetSampler(), hzbResult->GetImage().GetImageMipView(0), VK_IMAGE_LAYOUT_GENERAL }}, 0);
		}
		VansVKDescriptorManager::GetInstance()->CommitDescriptorUpdates();

	}



	void VansVKDevice::UpdateHZBDescriptorSets(VansRenderPassManager* renderPassManager)

	{

		VansMaterialManager* manager = m_Scene->GetMaterialManager();



		if (IsFeatureDescriptorCurrent(m_HZBDescSetGeneration))

		{

			return;

		}



		VansTexture* hzbResult = manager->GetRuntimeRenderTexture(VansMaterialManager::RT_HZB_RESULT);

		if (hzbResult == nullptr)

		{

			return;

		}



		MarkFeatureDescriptorCurrent(m_HZBDescSetGeneration);



		for (uint32_t mipIndex = 1; mipIndex < manager->m_HIZMipCount; ++mipIndex)

		{

			VansVKDescriptorManager::GetInstance()->BeginDescriptorUpdate();



			VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(manager->m_HZBDescriptorSets[mipIndex - 1], PassBinding::UAV_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, {

						{

							hzbResult->GetImage().GetSampler(),

							hzbResult->GetImage().GetImageMipView(mipIndex - 1),

							VK_IMAGE_LAYOUT_GENERAL

						}

					}, 0);

			VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(manager->m_HZBDescriptorSets[mipIndex - 1], PassBinding::UAV_IMAGE_0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, {

						{

							hzbResult->GetImage().GetSampler(),

							hzbResult->GetImage().GetImageMipView(mipIndex),

							VK_IMAGE_LAYOUT_GENERAL

						}

					}, 0);



			VansVKDescriptorManager::GetInstance()->CommitDescriptorUpdates();

		}

	}

	void VansVKDevice::AtrousFilterSSGI(VansRenderPassManager* renderPassManager, VansVKCommandBuffer& computeCmd)
	{
		VansMaterialManager* manager = m_Scene->GetMaterialManager();
		if (manager == nullptr || manager->m_SSGI.atrousShader == nullptr ||
			manager->m_SSGI.atrousSets.size() !=
				2u * VansCommandRecordingConfig::MaximumFramesInFlight)
			return;
		const uint32_t frameSlot = GetFrameResourceSlot();
		const uint32_t descriptorBase = 2u * frameSlot;

		const uint32_t temporalWrite = manager->m_SSGI.history.WriteIndex();
		VansTexture* temporalResult = manager->GetRuntimeRenderTexture(
			temporalWrite == 0u ? VansVKSSGI::TextureTemporalA : VansVKSSGI::TextureTemporalB);
		VansTexture* atrousIntermediate = manager->GetRuntimeRenderTexture(VansVKSSGI::TextureAtrousA);
		VansTexture* filteredResult = manager->GetRuntimeRenderTexture(VansVKSSGI::TextureFilterResult);
		if (temporalResult == nullptr || atrousIntermediate == nullptr || filteredResult == nullptr)
			return;

		const uint32_t gbufferTargetSlot = GetCurrentGBufferTargetSlot();
		auto& normal = renderPassManager->GetNormal(gbufferTargetSlot);
		auto& position = renderPassManager->GetGbuffer2(gbufferTargetSlot);
		auto& material = renderPassManager->GetGbuffer1(gbufferTargetSlot);
		auto* descriptorManager = VansVKDescriptorManager::GetInstance();
		auto bindPass = [&](VkDescriptorSet set, VansTexture* input, VansTexture* output)
		{
			descriptorManager->WriteImageDescriptor(set, SSGI_ATROUS_BINDING_INPUT_GI,
				VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, {{ input->GetImage().GetSampler(), input->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL }});
			descriptorManager->WriteImageDescriptor(set, SSGI_ATROUS_BINDING_NORMAL,
				VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, {{ normal.GetSampler(), normal.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }});
			descriptorManager->WriteImageDescriptor(set, SSGI_ATROUS_BINDING_POSITION,
				VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, {{ position.GetSampler(), position.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }});
			descriptorManager->WriteImageDescriptor(set, SSGI_ATROUS_BINDING_MATERIAL,
				VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, {{ material.GetSampler(), material.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }});
			descriptorManager->WriteImageDescriptor(set, SSGI_ATROUS_BINDING_OUTPUT_GI,
				VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, {{ output->GetImage().GetSampler(), output->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL }});
		};

		descriptorManager->BeginDescriptorUpdate();
		bindPass(manager->m_SSGI.atrousSets[descriptorBase], temporalResult, atrousIntermediate);
		bindPass(manager->m_SSGI.atrousSets[descriptorBase + 1u], atrousIntermediate, filteredResult);
		auto* coverageShader = manager->m_SSGI.filteredCoverageShader;
		if (coverageShader)
		{
			const auto& stats = manager->m_SSGI.directionalStats[frameSlot];
			descriptorManager->WriteBufferDescriptor(manager->m_SSGI.atrousSets[descriptorBase + 1u],
				SSGI_ATROUS_BINDING_FILTERED_COVERAGE, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
				{{ stats.GetNativeBuffer(), 0, stats.GetBufferSize() }});
		}
		descriptorManager->CommitDescriptorUpdates();

		computeCmd.EnsureComputeShader(*manager->m_SSGI.atrousShader,
			{ m_Scene->GetGlobalDescriptorSetLayout(), manager->m_SSGI.atrousLayout });
		const VkCommandBuffer commandBuffer = computeCmd.GetVKCommandBuffer();
		const Vans::VansGpuQueueLane queueLane = m_AsyncComputeEnabled
			? Vans::VansGpuQueueLane::Compute
			: Vans::VansGpuQueueLane::Graphics;
		for (uint32_t iteration = 0u; iteration < 2u; ++iteration)
		{
			const char* scopeName = iteration == 0u ? GIProfileScope(GICostStage::ScreenFilter1) : GIProfileScope(GICostStage::ScreenFilter2);
			VANS_GPU_SCOPE_LANE(commandBuffer, scopeName, queueLane);
			VansSSGIAtrousPushConstants params{};
			params.stepWidth = 1u << iteration;
			// 第一轮保留小尺度法线细节，第二轮适度放宽曲面和法线贴图的邻域权重。
			// 深度与材质 ID 仍保持严格边界，不会用曲面降噪换来跨物体漏光。
			params.planeToleranceScale = iteration == 0u ? 1.0f : 1.25f;
			params.normalPower = iteration == 0u ? 24.0f : 12.0f;
			params.materialWeight = 0.0f;
			computeCmd.DispatchCompute(*manager->m_SSGI.atrousShader, (m_RenderWidth + 7u) / 8u,
				(m_RenderHeight + 7u) / 8u, 1u,
				{ m_Scene->GetGlobalDescriptorSet(), manager->m_SSGI.atrousSets[descriptorBase + iteration] },
				&params, sizeof(params));
            m_RecordedGIConsumerWork.ssgi.filteredPixels += uint64_t(m_RenderWidth) * m_RenderHeight;
			if (iteration == 0u)
			{
				VkMemoryBarrier barrier{};
				barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
				barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
				barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
				computeCmd.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
					VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, { barrier });
			}
		}
		if (coverageShader)
		{
			RecordShaderWriteToReadMemoryDependency(computeCmd,
				VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
			computeCmd.EnsureComputeShader(*coverageShader,
				{ m_Scene->GetGlobalDescriptorSetLayout(), manager->m_SSGI.atrousLayout });
			computeCmd.DispatchCompute(*coverageShader, (m_RenderWidth + 15u) / 16u,
				(m_RenderHeight + 15u) / 16u, 1u,
				{ m_Scene->GetGlobalDescriptorSet(), manager->m_SSGI.atrousSets[descriptorBase + 1u] });
		}
	}

	void VansVKDevice::UpdateOcclusionHIZSeedDescriptorSet(VansRenderPassManager* renderPassManager)
	{
		VansMaterialManager* manager = m_Scene->GetMaterialManager();
		if (IsFeatureDescriptorCurrent(m_OcclusionHIZSeedDescSetGeneration))
			return;

		VansTexture* hzbResult = manager->GetRuntimeRenderTexture(VansMaterialManager::RT_HZB_OCCLUSION_RESULT);
		if (hzbResult == nullptr ||
			manager->m_OcclusionHIZSeedDescriptorSets.size() != VansCommandRecordingConfig::MaximumFramesInFlight ||
			renderPassManager->GetGBufferFrameTargetCount() == 0)
			return;

		MarkFeatureDescriptorCurrent(m_OcclusionHIZSeedDescSetGeneration);

		VansVKDescriptorManager::GetInstance()->BeginDescriptorUpdate();
		for (uint32_t slot = 0; slot < VansCommandRecordingConfig::MaximumFramesInFlight; ++slot)
		{
			const uint32_t targetSlot = std::min(slot, renderPassManager->GetGBufferFrameTargetCount() - 1);
			auto& position = renderPassManager->GetGbuffer2(targetSlot);
			const VkDescriptorSet set = manager->m_OcclusionHIZSeedDescriptorSets[slot];
			VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(
				set, HIZ_SEED_BINDING_POSITION, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
				{{ position.GetSampler(), position.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }}, 0);
			VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(
				set, HIZ_SEED_BINDING_HIZ_MIP0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
				{{ hzbResult->GetImage().GetSampler(), hzbResult->GetImage().GetImageMipView(0), VK_IMAGE_LAYOUT_GENERAL }}, 0);
		}
		VansVKDescriptorManager::GetInstance()->CommitDescriptorUpdates();
	}

	void VansVKDevice::UpdateOcclusionHZBDescriptorSets(VansRenderPassManager* renderPassManager)
	{
		(void)renderPassManager;
		VansMaterialManager* manager = m_Scene->GetMaterialManager();
		if (IsFeatureDescriptorCurrent(m_OcclusionHZBDescSetGeneration))
			return;

		VansTexture* hzbResult = manager->GetRuntimeRenderTexture(VansMaterialManager::RT_HZB_OCCLUSION_RESULT);
		if (hzbResult == nullptr)
			return;
		if (manager->m_OcclusionHZBDescriptorSets.size() < static_cast<size_t>(manager->m_HIZMipCount - 1))
			return;

		MarkFeatureDescriptorCurrent(m_OcclusionHZBDescSetGeneration);
		for (uint32_t mipIndex = 1; mipIndex < manager->m_HIZMipCount; ++mipIndex)
		{
			VansVKDescriptorManager::GetInstance()->BeginDescriptorUpdate();
			VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(
				manager->m_OcclusionHZBDescriptorSets[mipIndex - 1],
				PassBinding::UAV_IMAGE,
				VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
				{{ hzbResult->GetImage().GetSampler(), hzbResult->GetImage().GetImageMipView(mipIndex - 1), VK_IMAGE_LAYOUT_GENERAL }},
				0);
			VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(
				manager->m_OcclusionHZBDescriptorSets[mipIndex - 1],
				PassBinding::UAV_IMAGE_0,
				VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
				{{ hzbResult->GetImage().GetSampler(), hzbResult->GetImage().GetImageMipView(mipIndex), VK_IMAGE_LAYOUT_GENERAL }},
				0);
			VansVKDescriptorManager::GetInstance()->CommitDescriptorUpdates();
		}
	}


	void VansVKDevice::UpdateMainCameraHiZCullDescriptorSets(VansRenderPassManager* renderPassManager)

	{
		(void)renderPassManager;
		VansMaterialManager* manager = m_Scene ? m_Scene->GetMaterialManager() : nullptr;
		const uint32_t frameSlot = m_MainCameraVisibilityState.GetActiveFrameSlotIndex();
		if (manager == nullptr || frameSlot >= manager->m_MainCameraHiZCullDescriptorSets.size())
			return;

		VansTexture* hzbResult = manager->GetRuntimeRenderTexture(VansMaterialManager::RT_HZB_OCCLUSION_RESULT);
		if (hzbResult == nullptr)
			return;

		VansVKBuffer& objectBuffer = m_MainCameraVisibilityState.GetActiveCullObjectBuffer();
		VansVKBuffer& visibilityBuffer = m_MainCameraVisibilityState.GetActiveVisibilityBuffer();
		if (objectBuffer.GetNativeBuffer() == VK_NULL_HANDLE || visibilityBuffer.GetNativeBuffer() == VK_NULL_HANDLE)
			return;

		VansVKDescriptorManager::GetInstance()->BeginDescriptorUpdate();
		VansVKDescriptorManager::GetInstance()->WriteBufferDescriptor(
			manager->m_MainCameraHiZCullDescriptorSets[frameSlot],
			MAIN_CAMERA_HIZ_CULL_BINDING_OBJECTS,
			VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
			{{ objectBuffer.GetNativeBuffer(), 0, objectBuffer.GetBufferSize() }});
		VansVKDescriptorManager::GetInstance()->WriteBufferDescriptor(
			manager->m_MainCameraHiZCullDescriptorSets[frameSlot],
			MAIN_CAMERA_HIZ_CULL_BINDING_VISIBILITY,
			VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
			{{ visibilityBuffer.GetNativeBuffer(), 0, visibilityBuffer.GetBufferSize() }});
		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(
			manager->m_MainCameraHiZCullDescriptorSets[frameSlot],
			MAIN_CAMERA_HIZ_CULL_BINDING_HIZ,
			VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
			{{ hzbResult->GetImage().GetSampler(), hzbResult->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL }});
		VansVKDescriptorManager::GetInstance()->CommitDescriptorUpdates();
	}

	void VansVKDevice::UpdateMainCameraHiZCull(VansRenderPassManager* renderPassManager, VansVKCommandBuffer& computeCmd)

	{
        // Freeze the retired result before Upload can resize it and before the new GPU clear.
        m_MainCameraVisibilityState.RecordGpuDrawSnapshot(*this,computeCmd);
		if (m_Scene == nullptr || !m_MainCameraVisibilityState.HasActiveCandidates())
			return;

		VansMaterialManager* manager = m_Scene->GetMaterialManager();
		const uint32_t frameSlot = m_MainCameraVisibilityState.GetActiveFrameSlotIndex();
		if (manager == nullptr || manager->m_MainCameraHiZCullShader == nullptr ||
			manager->m_MainCameraHiZCullSetLayout == VK_NULL_HANDLE ||
			frameSlot >= manager->m_MainCameraHiZCullDescriptorSets.size())
		{
			return;
		}
		VansTexture* hzbResult = manager->GetRuntimeRenderTexture(VansMaterialManager::RT_HZB_OCCLUSION_RESULT);
		if (hzbResult == nullptr)
			return;
		if (!m_MainCameraVisibilityState.UploadActiveCandidates(*this))
			return;

		UpdateMainCameraHiZCullDescriptorSets(renderPassManager);
        m_MainCameraVisibilityState.InitializeActiveVisibilityGpu(computeCmd);

		VkMemoryBarrier hostToCompute = {};
		hostToCompute.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
		hostToCompute.srcAccessMask = VK_ACCESS_HOST_WRITE_BIT;
		hostToCompute.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
		computeCmd.PipelineBarrier(
			VK_PIPELINE_STAGE_HOST_BIT,
			VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
			{ hostToCompute });

		VansMainCameraHiZCullPushConstants pc{};
		pc.objectCount = m_MainCameraVisibilityState.GetActiveCandidateCount();
		pc.hizMipCount = manager->m_HIZMipCount;
		pc.hizEnabled = 1;
		pc.frameIndex = static_cast<uint32_t>(m_RenderFrameNumber);
		pc.depthBiasMeters = m_MainCameraVisibilityState.GetActiveSettings().depthBiasMeters;
		pc.maxScreenCoverageForCull = m_MainCameraVisibilityState.GetActiveSettings().maxScreenCoverageForCull;

		const uint32_t groups = (pc.objectCount + 63u) / 64u;
		computeCmd.EnsureComputeShader(*manager->m_MainCameraHiZCullShader,
			{ m_Scene->GetGlobalDescriptorSetLayout(), manager->m_MainCameraHiZCullSetLayout });
		computeCmd.DispatchCompute(*manager->m_MainCameraHiZCullShader,
			groups, 1, 1,
			{ m_Scene->GetGlobalDescriptorSet(), manager->m_MainCameraHiZCullDescriptorSets[frameSlot] },
			&pc,
			sizeof(pc));

		VkMemoryBarrier computeToHost = {};
		computeToHost.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
		computeToHost.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
		computeToHost.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
		computeCmd.PipelineBarrier(
			VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
			VK_PIPELINE_STAGE_HOST_BIT,
			{ computeToHost });

		m_MainCameraVisibilityState.MarkDispatched(m_CameraData.lastViewMatrix);
	}



	bool VansVKDevice::UpdateSSRDescriptorSets(VansRenderPassManager* renderPassManager)
	{
		if (renderPassManager == nullptr || m_Scene == nullptr)
			return false;
		auto* manager = m_Scene->GetMaterialManager();
		const auto frameSlot = GetFrameResourceSlot();
		if (!manager || !manager->m_SSRClassifyShader || !manager->m_SSRPrepareIndirectShader ||
			!manager->m_SSRTraceShader || !manager->m_SSRTemporalAAShader ||
			!manager->m_SSRTraceSetLayout || !manager->m_SSRAASetLayout ||
			manager->m_SSRTraceDescriptorSets.size() <= frameSlot ||
			manager->m_SSRAADescriptorSets.size() <= frameSlot ||
			!manager->m_SSRTraceDescriptorSets[frameSlot] || !manager->m_SSRAADescriptorSets[frameSlot] ||
			!manager->m_SSRRayListBuffer.GetNativeBuffer() || !manager->m_SSRTraceControlBuffer.GetNativeBuffer())
			return false;

		if (IsFeatureDescriptorCurrent(m_SSRDescSetGeneration[frameSlot]))
			return true;

		const auto getTexture = [manager](const char* name) {
			return manager->GetRuntimeRenderTexture(name);
		};
		auto* hzb = getTexture(VansMaterialManager::RT_HZB_RESULT);
		auto* radiance = getTexture(VansMaterialManager::RT_SSR_RESULT);
		auto* hitDistance = getTexture(VansMaterialManager::RT_SSR_HIT_DISTANCE);
		auto* historyA = getTexture(VansMaterialManager::RT_SSRAA_RESULT_A);
		auto* historyB = getTexture(VansMaterialManager::RT_SSRAA_RESULT_B);
		auto* result = getTexture(VansMaterialManager::RT_SSRAA_RESULT);
		auto* surfaceA = getTexture(VansMaterialManager::RT_SSR_SURFACE_A);
		auto* surfaceB = getTexture(VansMaterialManager::RT_SSR_SURFACE_B);
		for (auto* texture : {hzb, radiance, hitDistance, historyA, historyB, result, surfaceA, surfaceB})
			if (!texture || !texture->GetImage().GetImageView())
				return false;

		const auto targetSlot = GetCurrentGBufferTargetSlot();
		auto& normal = renderPassManager->GetNormal(targetSlot);
		auto& position = renderPassManager->GetGbuffer2(targetSlot);
		auto& roughness = renderPassManager->GetGbuffer0(targetSlot);
		auto& motion = renderPassManager->GetMotionVector(targetSlot);
		auto& color = renderPassManager->GetColor();

		const auto traceSet = manager->m_SSRTraceDescriptorSets[frameSlot];
		const auto temporalSet = manager->m_SSRAADescriptorSets[frameSlot];
		auto* descriptors = VansVKDescriptorManager::GetInstance();
		const auto sample = [&](VkDescriptorSet set, uint32_t binding, VansVKImage& image,
			VkImageLayout layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
		{
			descriptors->WriteImageDescriptor(set, binding, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
				{{image.GetSampler(), image.GetImageView(), layout}}, 0);
		};
		const auto storage = [&](VkDescriptorSet set, uint32_t binding, VansTexture* texture)
		{
			descriptors->WriteImageDescriptor(set, binding, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
				{{VK_NULL_HANDLE, texture->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL}}, 0);
		};
		const auto buffer = [&](uint32_t binding, const VansVKBuffer& value)
		{
			descriptors->WriteBufferDescriptor(traceSet, binding, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
				{{value.GetNativeBuffer(), 0, value.GetBufferSize()}}, 0);
		};

		descriptors->BeginDescriptorUpdate();
		sample(traceSet, SSR_TRACE_BINDING_NORMAL, normal);
		sample(traceSet, SSR_TRACE_BINDING_ROUGHNESS, roughness);
		sample(traceSet, SSR_TRACE_BINDING_POSITION, position);
		sample(traceSet, SSR_TRACE_BINDING_HIZ, hzb->GetImage(), VK_IMAGE_LAYOUT_GENERAL);
		storage(traceSet, SSR_TRACE_BINDING_RESULT, radiance);
		storage(traceSet, SSR_TRACE_BINDING_HIT_DISTANCE, hitDistance);
		buffer(SSR_TRACE_BINDING_RAY_LIST, manager->m_SSRRayListBuffer);
		buffer(SSR_TRACE_BINDING_CONTROL, manager->m_SSRTraceControlBuffer);
		sample(traceSet, SSR_TRACE_BINDING_COLOR, color, VK_IMAGE_LAYOUT_GENERAL);
		sample(traceSet, SSR_TRACE_BINDING_MOTION, motion);
		sample(temporalSet, SSR_TAA_BINDING_COLOR, radiance->GetImage(), VK_IMAGE_LAYOUT_GENERAL);
		sample(temporalSet, SSR_TAA_BINDING_POSITION, position);
		storage(temporalSet, SSR_TAA_BINDING_RESULT_A, historyA);
		storage(temporalSet, SSR_TAA_BINDING_RESULT_B, historyB);
		storage(temporalSet, SSR_TAA_BINDING_RESULT, result);
		sample(temporalSet, SSR_TAA_BINDING_MOTION_VECTOR, motion);
		sample(temporalSet, SSR_TAA_BINDING_NORMAL, normal);
		sample(temporalSet, SSR_TAA_BINDING_ROUGHNESS, roughness);
		storage(temporalSet, SSR_TAA_BINDING_SURFACE_A, surfaceA);
		storage(temporalSet, SSR_TAA_BINDING_SURFACE_B, surfaceB);
		sample(temporalSet, SSR_TAA_BINDING_HIT_DISTANCE, hitDistance->GetImage(), VK_IMAGE_LAYOUT_GENERAL);
		descriptors->CommitDescriptorUpdates();

		MarkFeatureDescriptorCurrent(m_SSRDescSetGeneration[frameSlot]);
		return true;
	}


	void VansVKDevice::UpdateHZB(VansRenderPassManager* renderPassManager, VansVKCommandBuffer& computeCmd)

	{

		UpdateHIZSeedDescriptorSet(renderPassManager);

		UpdateHZBDescriptorSets(renderPassManager);
		UpdateOcclusionHIZSeedDescriptorSet(renderPassManager);
		UpdateOcclusionHZBDescriptorSets(renderPassManager);



		VansMaterialManager* manager = m_Scene->GetMaterialManager();

		VansTexture* hzbResult = manager->GetRuntimeRenderTexture(VansMaterialManager::RT_HZB_RESULT);
		VansTexture* occlusionHZBResult = manager->GetRuntimeRenderTexture(VansMaterialManager::RT_HZB_OCCLUSION_RESULT);

		if (hzbResult == nullptr || occlusionHZBResult == nullptr ||
			manager->m_HIZSeedShader == nullptr || manager->m_HZBShader == nullptr ||
			manager->m_OcclusionHIZSeedShader == nullptr || manager->m_OcclusionHZBShader == nullptr ||
			manager->m_HIZSeedDescriptorSets.empty() || manager->m_OcclusionHIZSeedDescriptorSets.empty() ||
			manager->m_HZBDescriptorSets.size() < static_cast<size_t>(manager->m_HIZMipCount - 1) ||
			manager->m_OcclusionHZBDescriptorSets.size() < static_cast<size_t>(manager->m_HIZMipCount - 1))

		{

			return;

		}



		int seedGroupsX = (int)std::ceilf(m_RenderWidth  / 16.0f);

		int seedGroupsY = (int)std::ceilf(m_RenderHeight / 16.0f);

		computeCmd.EnsureComputeShader(*manager->m_HIZSeedShader, { m_Scene->GetGlobalDescriptorSetLayout(), manager->m_HIZSeedSetLayout });

		computeCmd.DispatchCompute(*manager->m_HIZSeedShader, seedGroupsX, seedGroupsY, 1,

			{ m_Scene->GetGlobalDescriptorSet(), manager->m_HIZSeedDescriptorSets[GetCurrentGBufferTargetSlot()] });
		computeCmd.EnsureComputeShader(*manager->m_OcclusionHIZSeedShader, { m_Scene->GetGlobalDescriptorSetLayout(), manager->m_OcclusionHIZSeedSetLayout });
		computeCmd.DispatchCompute(*manager->m_OcclusionHIZSeedShader, seedGroupsX, seedGroupsY, 1,

			{ m_Scene->GetGlobalDescriptorSet(), manager->m_OcclusionHIZSeedDescriptorSets[GetCurrentGBufferTargetSlot()] });



		VkMemoryBarrier seedBarrier = {};

		seedBarrier.sType         = VK_STRUCTURE_TYPE_MEMORY_BARRIER;

		seedBarrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;

		seedBarrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

		computeCmd.PipelineBarrier(

			VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,

			VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,

			{ seedBarrier });



		for (uint32_t mipIndex = 1; mipIndex < manager->m_HIZMipCount; ++mipIndex)

		{

			const uint32_t mipWidth = std::max(1u, m_RenderWidth >> mipIndex);
			const uint32_t mipHeight = std::max(1u, m_RenderHeight >> mipIndex);
			int threadGroupSizeX = (int)std::ceilf(mipWidth / 16.0f);

			int threadGroupSizeY = (int)std::ceilf(mipHeight / 16.0f);



			computeCmd.EnsureComputeShader(*manager->m_HZBShader, { m_Scene->GetGlobalDescriptorSetLayout(), manager->m_HZBTexSetLayouts[mipIndex - 1] });

			computeCmd.DispatchCompute(*manager->m_HZBShader, threadGroupSizeX, threadGroupSizeY, 1,

				{ m_Scene->GetGlobalDescriptorSet(), manager->m_HZBDescriptorSets[mipIndex - 1] });
			computeCmd.EnsureComputeShader(*manager->m_OcclusionHZBShader, { m_Scene->GetGlobalDescriptorSetLayout(), manager->m_OcclusionHZBTexSetLayouts[mipIndex - 1] });

			computeCmd.DispatchCompute(*manager->m_OcclusionHZBShader, threadGroupSizeX, threadGroupSizeY, 1,

				{ m_Scene->GetGlobalDescriptorSet(), manager->m_OcclusionHZBDescriptorSets[mipIndex - 1] });



			VkMemoryBarrier mipBarrier = {};

			mipBarrier.sType         = VK_STRUCTURE_TYPE_MEMORY_BARRIER;

			mipBarrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;

			mipBarrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

			computeCmd.PipelineBarrier(

				VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,

				VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,

				{ mipBarrier });

		}

	}



	void VansVKDevice::UpdateScreenSpaceShadowSets(VansRenderPassManager* renderPassManager)
	{
		VansMaterialManager* manager = m_Scene->GetMaterialManager();
		if (IsFeatureDescriptorCurrent(m_ScreenSpaceShadowDescSetGeneration)) return;

		VansTexture* hzb = manager->GetRuntimeRenderTexture(VansMaterialManager::RT_HZB_RESULT);
		VansTexture* out = manager->GetRuntimeRenderTexture(VansMaterialManager::RT_SCREEN_SPACE_SHADOW_RESULT);
		VansTexture* minMax = manager->GetRuntimeRenderTexture(VansMaterialManager::RT_CASCADE_SHADOW_MIN_MAX);
		if (hzb == nullptr || out == nullptr || minMax == nullptr ||
			manager->m_ScreenSpaceShadowDescriptorSets.size() != VansCommandRecordingConfig::MaximumFramesInFlight ||
			renderPassManager->GetGBufferFrameTargetCount() == 0 ||
			manager->m_CascadeShadowMinMaxDescriptorSets.size() < manager->m_CascadeShadowMinMaxMipCount)
			return;

		auto* desc = VansVKDescriptorManager::GetInstance();
		desc->BeginDescriptorUpdate();
		// Seed mip: 4x4 D32 blocks become one (min,max) texel in each packed
		// cascade tile.
		desc->WriteImageDescriptor(manager->m_CascadeShadowMinMaxDescriptorSets[0], CASCADE_MIN_MAX_BINDING_INPUT, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
			{{ renderPassManager->GetCascadeShadowSampler(), renderPassManager->GetCascadeShadowArrayView(), VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL }});
		desc->WriteImageDescriptor(manager->m_CascadeShadowMinMaxDescriptorSets[0], CASCADE_MIN_MAX_BINDING_OUTPUT, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
			{{ minMax->GetImage().GetSampler(), minMax->GetImage().GetImageMipView(0), VK_IMAGE_LAYOUT_GENERAL }});
		for (uint32_t mip = 1; mip < manager->m_CascadeShadowMinMaxMipCount; ++mip)
		{
			desc->WriteImageDescriptor(manager->m_CascadeShadowMinMaxDescriptorSets[mip], CASCADE_MIN_MAX_BINDING_INPUT, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
				{{ minMax->GetImage().GetSampler(), minMax->GetImage().GetImageMipView(int(mip - 1)), VK_IMAGE_LAYOUT_GENERAL }});
			desc->WriteImageDescriptor(manager->m_CascadeShadowMinMaxDescriptorSets[mip], CASCADE_MIN_MAX_BINDING_OUTPUT, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
				{{ minMax->GetImage().GetSampler(), minMax->GetImage().GetImageMipView(int(mip)), VK_IMAGE_LAYOUT_GENERAL }});
		}
		for (uint32_t slot = 0; slot < VansCommandRecordingConfig::MaximumFramesInFlight; ++slot)
		{
			const uint32_t targetSlot = std::min(slot, renderPassManager->GetGBufferFrameTargetCount() - 1u);
			auto& normal = renderPassManager->GetNormal(targetSlot);
			auto& gbuffer2 = renderPassManager->GetGbuffer2(targetSlot);
			auto& receiverMaterial = renderPassManager->GetGbuffer1(targetSlot);
            auto& terrainHeightOffset = renderPassManager->GetTerrainShadowHeightOffset(targetSlot);
			const VkDescriptorSet set = manager->m_ScreenSpaceShadowDescriptorSets[slot];
            desc->WriteImageDescriptor(set, SSS_BINDING_TERRAIN_HEIGHT_OFFSET, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                {{ terrainHeightOffset.GetSampler(), terrainHeightOffset.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }});
			desc->WriteImageDescriptor(set, SSS_BINDING_RECEIVER_MATERIAL, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
				{{ receiverMaterial.GetSampler(), receiverMaterial.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }});
			desc->WriteImageDescriptor(set, SSS_BINDING_NORMAL, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, {{ normal.GetSampler(), normal.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }});
			desc->WriteImageDescriptor(set, SSS_BINDING_GBUFFER2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, {{ gbuffer2.GetSampler(), gbuffer2.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }});
			desc->WriteImageDescriptor(set, SSS_BINDING_HIZ, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, {{ hzb->GetImage().GetSampler(), hzb->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL }});
			desc->WriteImageDescriptor(set, SSS_BINDING_RESULT, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, {{ out->GetImage().GetSampler(), out->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL }});
			desc->WriteBufferDescriptor(set, SSS_BINDING_PARAMS, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, {{ manager->m_ScreenSpaceShadowParamsCBBuffer.GetNativeBuffer(), 0, manager->m_ScreenSpaceShadowParamsCBBuffer.GetBufferSize() }});
			desc->WriteImageDescriptor(set, SSS_BINDING_CASCADE_DEPTH, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
				{{ renderPassManager->GetCascadeShadowSampler(), renderPassManager->GetCascadeShadowArrayView(), VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL }});
			desc->WriteImageDescriptor(set, SSS_BINDING_CASCADE_COMPARE, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
				{{ renderPassManager->GetCascadeShadowCompareSampler(), renderPassManager->GetCascadeShadowArrayView(), VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL }});
            auto& worldDepth=renderPassManager->GetWorldShadowImage();
            auto& worldParams=renderPassManager->GetWorldShadowSampleBuffer(slot);
            desc->WriteImageDescriptor(set,SSS_BINDING_WORLD_SHADOW,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                {{worldDepth.GetSampler(),worldDepth.GetImageView(),VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL}});
            desc->WriteBufferDescriptor(set,SSS_BINDING_WORLD_SHADOW_PARAMS,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                {{worldParams.GetNativeBuffer(),0,sizeof(VansWorldShadowData)}});
			desc->WriteImageDescriptor(set, SSS_BINDING_CASCADE_MIN_MAX, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
				{{ minMax->GetImage().GetSampler(), minMax->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL }});
		}
		desc->CommitDescriptorUpdates();
		MarkFeatureDescriptorCurrent(m_ScreenSpaceShadowDescSetGeneration);
	}

	void VansVKDevice::UpdateScreenSpaceShadow(VansRenderPassManager* renderPassManager, VansVKCommandBuffer& computeCmd)
	{
		UpdateScreenSpaceShadowSets(renderPassManager);
		VansMaterialManager* manager = m_Scene->GetMaterialManager();
		if (manager->m_ScreenSpaceShadowShader == nullptr ||
			manager->m_CascadeShadowMinMaxSeedShader == nullptr ||
			manager->m_CascadeShadowMinMaxReduceShader == nullptr ||
			manager->m_ScreenSpaceShadowDescriptorSets.empty() ||
			manager->m_CascadeShadowMinMaxDescriptorSets.size() < manager->m_CascadeShadowMinMaxMipCount ||
			manager->m_CascadeShadowMinMaxMipCount == 0)
			return;

		const uint32_t cascadeSize = kVansRenderBootstrapSettings.cascadeShadowMapSize;
		const uint32_t baseSize = (std::max)(cascadeSize / 4u, 1u);
		const uint32_t cascadeCount = kVansRenderBootstrapSettings.cascadeCount;
		computeCmd.EnsureComputeShader(*manager->m_CascadeShadowMinMaxSeedShader,
			{ manager->m_CascadeShadowMinMaxSetLayout });
		computeCmd.DispatchCompute(*manager->m_CascadeShadowMinMaxSeedShader,
			(baseSize + 7u) / 8u, (baseSize + 7u) / 8u, cascadeCount,
			{ manager->m_CascadeShadowMinMaxDescriptorSets[0] });

		VkMemoryBarrier minMaxBarrier = {};
		minMaxBarrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
		minMaxBarrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
		minMaxBarrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
		computeCmd.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
			VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, { minMaxBarrier });

		for (uint32_t mip = 1; mip < manager->m_CascadeShadowMinMaxMipCount; ++mip)
		{
			const uint32_t mipSize = (std::max)(baseSize >> mip, 1u);
			computeCmd.EnsureComputeShader(*manager->m_CascadeShadowMinMaxReduceShader,
				{ manager->m_CascadeShadowMinMaxSetLayout });
			computeCmd.DispatchCompute(*manager->m_CascadeShadowMinMaxReduceShader,
				(mipSize + 7u) / 8u, (mipSize + 7u) / 8u, cascadeCount,
				{ manager->m_CascadeShadowMinMaxDescriptorSets[mip] });
			computeCmd.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
				VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, { minMaxBarrier });
		}

		uint32_t dispatchW = (std::max)(m_RenderWidth, 1u);
		uint32_t dispatchH = (std::max)(m_RenderHeight, 1u);
		computeCmd.EnsureComputeShader(*manager->m_ScreenSpaceShadowShader, { m_Scene->GetGlobalDescriptorSetLayout(), manager->m_ScreenSpaceShadowSetLayout });
		computeCmd.DispatchCompute(*manager->m_ScreenSpaceShadowShader, (dispatchW + 7) / 8, (dispatchH + 7) / 8, 1, { m_Scene->GetGlobalDescriptorSet(), manager->m_ScreenSpaceShadowDescriptorSets[GetCurrentGBufferTargetSlot()] });
	}

	void VansVKDevice::UpdatePunctualShadowDebugPreview(
		VansRenderPassManager* renderPassManager,
		VansVKCommandBuffer& computeCmd)
	{
		VansMaterialManager* manager = m_Scene->GetMaterialManager();
		if (manager == nullptr || renderPassManager == nullptr)
			return;

		if (!m_PunctualShadowFrameState.ConsumeDebugPreviewRefreshRequest())
			return;

		VansTexture* preview = manager->GetRuntimeRenderTexture(
			VansMaterialManager::RT_PUNCTUAL_SHADOW_DEBUG_PREVIEW);
		const std::uint32_t frameSlot = GetFrameResourceSlot();
		if (preview == nullptr || manager->m_PunctualShadowDebugShader == nullptr ||
			manager->m_PunctualShadowDebugDescriptorSets.size() <= frameSlot)
			return;
		const VkDescriptorSet descriptorSet =
			manager->m_PunctualShadowDebugDescriptorSets[frameSlot];

		auto* desc = VansVKDescriptorManager::GetInstance();
		desc->BeginDescriptorUpdate();
		// Use a non-comparison sampler. Comparison samplers are reserved for the
		// production shadow test and cannot expose raw D32 values to this resolve.
		desc->WriteImageDescriptor(
			descriptorSet,
			PUNCTUAL_SHADOW_DEBUG_BINDING_ATLAS,
			VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
			renderPassManager->GetPunctualShadowRawDescriptorInfos(
				renderPassManager->GetCascadeShadowSampler()));
		desc->WriteImageDescriptor(
			descriptorSet,
			PUNCTUAL_SHADOW_DEBUG_BINDING_RESULT,
			VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
			{{ preview->GetImage().GetSampler(), preview->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL }});
		desc->CommitDescriptorUpdates();

		computeCmd.EnsureComputeShader(
			*manager->m_PunctualShadowDebugShader,
			{ manager->m_PunctualShadowDebugSetLayout });
		computeCmd.DispatchCompute(
			*manager->m_PunctualShadowDebugShader,
			(static_cast<uint32_t>(preview->GetWidth()) + 7u) / 8u,
			(static_cast<uint32_t>(preview->GetHeight()) + 7u) / 8u,
			1,
			{ descriptorSet });
		CurrentFrameContext().punctualShadowDebugPreviewWritten = true;
	}

	void VansVKDevice::UpdateSSR(VansRenderPassManager* renderPassManager, VansVKCommandBuffer& computeCmd)
	{
		if (!UpdateSSRDescriptorSets(renderPassManager))
			return;
		VansMaterialManager* manager = m_Scene->GetMaterialManager();
		const std::uint32_t frameSlot = GetFrameResourceSlot();
		const VkCommandBuffer commandBuffer = computeCmd.GetVKCommandBuffer();
		// Both the single-queue path and the independent SSR submission run on graphics.
		constexpr Vans::VansGpuQueueLane queueLane = Vans::VansGpuQueueLane::Graphics;

		VkBuffer controlBuffer = manager->m_SSRTraceControlBuffer.GetNativeBuffer();
		const std::vector<VkDescriptorSet> traceSets = {
			m_Scene->GetGlobalDescriptorSet(), manager->m_SSRTraceDescriptorSets[frameSlot] };

		// rayCount and VkDispatchIndirectCommand share one 16-byte GPU buffer.
		// Resetting on the command buffer keeps the resource device-local and
		// avoids a host readback in the asynchronous rendering path.
		computeCmd.FillBuffer(controlBuffer, 0, manager->m_SSRTraceControlBuffer.GetBufferSize(), 0u);
		VkMemoryBarrier transferToClassify = {};
		transferToClassify.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
		transferToClassify.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		transferToClassify.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
		computeCmd.PipelineBarrier(
			VK_PIPELINE_STAGE_TRANSFER_BIT,
			VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
			{ transferToClassify });

		{
			VANS_GPU_SCOPE_LANE(commandBuffer, "SSR.Classify", queueLane);
			const auto traceWidth = VansSSRTraceExtent(m_RenderWidth);
			const auto traceHeight = VansSSRTraceExtent(m_RenderHeight);
			computeCmd.EnsureComputeShader(*manager->m_SSRClassifyShader,
				{ m_Scene->GetGlobalDescriptorSetLayout(), manager->m_SSRTraceSetLayout });
			computeCmd.DispatchCompute(*manager->m_SSRClassifyShader,
				(traceWidth + 7) / 8, (traceHeight + 7) / 8, 1, traceSets);
		}
		VkMemoryBarrier classifyToPrepare = {};
		classifyToPrepare.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
		classifyToPrepare.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
		classifyToPrepare.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
		computeCmd.PipelineBarrier(
			VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
			VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
			{ classifyToPrepare });

		{
			VANS_GPU_SCOPE_LANE(commandBuffer, "SSR.PrepareIndirect", queueLane);
			computeCmd.EnsureComputeShader(*manager->m_SSRPrepareIndirectShader,
				{ m_Scene->GetGlobalDescriptorSetLayout(), manager->m_SSRTraceSetLayout });
			computeCmd.DispatchCompute(*manager->m_SSRPrepareIndirectShader, 1, 1, 1, traceSets);
		}

		VkMemoryBarrier prepareToTrace = {};
		prepareToTrace.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
		prepareToTrace.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
		prepareToTrace.dstAccessMask =
			VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
		computeCmd.PipelineBarrier(
			VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
			VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,
			{ prepareToTrace });

		{
			VANS_GPU_SCOPE_LANE(commandBuffer, "SSR.Trace", queueLane);
			computeCmd.EnsureComputeShader(*manager->m_SSRTraceShader,
				{ m_Scene->GetGlobalDescriptorSetLayout(), manager->m_SSRTraceSetLayout });
			computeCmd.DispatchComputeIndirect(
				*manager->m_SSRTraceShader, controlBuffer, sizeof(uint32_t), traceSets,
				&m_TemporalReprojectionJitterUV, sizeof(m_TemporalReprojectionJitterUV));
		}
		RecordShaderWriteToReadMemoryDependency(computeCmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
		{
			VANS_GPU_SCOPE_LANE(commandBuffer, "SSR.TemporalAA", queueLane);
			computeCmd.EnsureComputeShader(*manager->m_SSRTemporalAAShader, { m_Scene->GetGlobalDescriptorSetLayout(), manager->m_SSRAASetLayout });
			computeCmd.DispatchCompute(*manager->m_SSRTemporalAAShader, (m_RenderWidth + 7) / 8, (m_RenderHeight + 7) / 8, 1,
				{ m_Scene->GetGlobalDescriptorSet(), manager->m_SSRAADescriptorSets[frameSlot] },
				&m_TemporalReprojectionJitterUV, sizeof(m_TemporalReprojectionJitterUV));
		}
	}

	void VansVKDevice::UpdateAmbientSkyCache(VansVKCommandBuffer& computeCmd)
	{
		VansMaterialManager* manager = m_Scene ? m_Scene->GetMaterialManager() : nullptr;
		const auto& settings = m_Scene->GetGISettings().ambientSkyCache;
		const std::uint32_t frameSlot = GetFrameResourceSlot();
		if (manager == nullptr || !settings.enabled || manager->m_AmbientSkyCache.shader == nullptr ||
			frameSlot >= manager->m_AmbientSkyCache.sets.size() ||
			manager->m_AmbientSkyCache.params[frameSlot].GetNativeBuffer() == VK_NULL_HANDLE)
			return;
		const VkDescriptorSet cacheSet = manager->m_AmbientSkyCache.sets[frameSlot];

		VansTexture* cacheX = manager->GetRuntimeRenderTexture(VansVKAmbientSkyCache::TextureX);
		VansTexture* cacheY = manager->GetRuntimeRenderTexture(VansVKAmbientSkyCache::TextureY);
		VansTexture* cacheZ = manager->GetRuntimeRenderTexture(VansVKAmbientSkyCache::TextureZ);
		if (cacheX == nullptr || cacheY == nullptr || cacheZ == nullptr || rayTracingContext.GetGIWorld() == nullptr)
			return;
		m_AmbientSkyCacheFrameRecorded = true;
		VANS_GPU_SCOPE_LANE(computeCmd.GetVKCommandBuffer(), GIProfileScope(GICostStage::AmbientSky),
			m_AsyncComputeEnabled ? Vans::VansGpuQueueLane::Compute : Vans::VansGpuQueueLane::Graphics);

		constexpr uint32_t gridX = 16u, gridY = 8u, gridZ = 16u;
		const float spacing = settings.gridSpacing;
		const glm::vec3 cameraPosition = m_Scene->GetCamera()
			? glm::vec3(m_Scene->GetCamera()->GetPosition()) : glm::vec3(0.0f);
		const glm::vec3 cacheDimensions = glm::vec3(gridX, gridY, gridZ);
		const glm::vec3 cacheSize = cacheDimensions * spacing;
		const glm::vec3 cacheMin = manager->m_AmbientSkyCache.origin;
		// Keep the current logical grid while the camera remains in its inner
		// half.  This avoids re-centering on ordinary camera jitter and preserves
		// all already queried cells when a real shift is needed.
		const bool forceFullClear = !manager->m_AmbientSkyCache.initialized;
		const bool outsideInnerCache =
			forceFullClear ||
			glm::any(glm::lessThan(cameraPosition, cacheMin + cacheSize * 0.25f)) ||
			glm::any(glm::greaterThanEqual(cameraPosition, cacheMin + cacheSize * 0.75f));
		const glm::vec3 previousOrigin = manager->m_AmbientSkyCache.origin;
		bool recentered = false;
		if (outsideInnerCache)
		{
			const glm::vec3 snapped = glm::floor(cameraPosition / spacing) * spacing;
			const glm::vec3 newOrigin = snapped - cacheSize * 0.5f;
			const glm::ivec3 deltaCells = glm::ivec3(glm::round((newOrigin - previousOrigin) / spacing));
			auto wrap = [](int value, int dimension)
			{
				const int remainder = value % dimension;
				return remainder < 0 ? remainder + dimension : remainder;
			};
			manager->m_AmbientSkyCache.ringOffset = forceFullClear
				? glm::ivec3(0)
				: glm::ivec3(
					wrap(manager->m_AmbientSkyCache.ringOffset.x + deltaCells.x, static_cast<int>(gridX)),
					wrap(manager->m_AmbientSkyCache.ringOffset.y + deltaCells.y, static_cast<int>(gridY)),
					wrap(manager->m_AmbientSkyCache.ringOffset.z + deltaCells.z, static_cast<int>(gridZ)));
			manager->m_AmbientSkyCache.origin = newOrigin;
			manager->m_AmbientSkyCache.frameOffset = 0u;
			manager->m_AmbientSkyCache.initialized = true;
			recentered = glm::dot(newOrigin - previousOrigin, newOrigin - previousOrigin) > 1e-6f;
			if (recentered)
			{
				VANS_LOG("[AmbientSkyCache] recenter origin=(" << newOrigin.x << "," << newOrigin.y << "," << newOrigin.z
					<< ") ring=(" << manager->m_AmbientSkyCache.ringOffset.x << ","
					<< manager->m_AmbientSkyCache.ringOffset.y << "," << manager->m_AmbientSkyCache.ringOffset.z << ")");
			}
		}

		VansAmbientSkyCacheParameters params{};
		params.originAndSpacing = glm::vec4(manager->m_AmbientSkyCache.origin, spacing);
		params.ringOffset = glm::ivec4(manager->m_AmbientSkyCache.ringOffset, 0);
		// One complete cell evaluates six directions. Settings are already normalized
		// by the GI owner; dispatch and rotation consume the same authored work unit.
		const uint32_t cellQueries = settings.cellUpdatesPerFrame;
		params.gridAndQuery = glm::uvec4(gridX, gridY, gridZ, cellQueries);
		manager->m_AmbientSkyCache.params[frameSlot].SetBufferData(&params, 0, sizeof(params));
		VansAmbientSkyCacheParameters info = params;
		info.gridAndQuery.w = GetAmbientSkyCacheDebugMode();
		manager->m_AmbientSkyCache.info[frameSlot].SetBufferData(&info, 0, sizeof(info));

		auto* descriptors = VansVKDescriptorManager::GetInstance();
		descriptors->BeginDescriptorUpdate();
		descriptors->WriteImageDescriptor(cacheSet, AMBIENT_SKY_CACHE_OUTPUT_X,
			VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, {{ cacheX->GetImage().GetSampler(), cacheX->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL }});
		descriptors->WriteImageDescriptor(cacheSet, AMBIENT_SKY_CACHE_OUTPUT_Y,
			VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, {{ cacheY->GetImage().GetSampler(), cacheY->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL }});
		descriptors->WriteImageDescriptor(cacheSet, AMBIENT_SKY_CACHE_OUTPUT_Z,
			VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, {{ cacheZ->GetImage().GetSampler(), cacheZ->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL }});
		descriptors->WriteBufferDescriptor(cacheSet, AMBIENT_SKY_CACHE_PARAMS,
			VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, {{ manager->m_AmbientSkyCache.params[frameSlot].GetNativeBuffer(), 0,
				manager->m_AmbientSkyCache.params[frameSlot].GetBufferSize() }});
		descriptors->CommitDescriptorUpdates();

		computeCmd.EnsureComputeShader(*manager->m_AmbientSkyCache.shader,
			{ m_Scene->GetGlobalDescriptorSetLayout(), manager->m_AmbientSkyCache.layout, rayTracingContext.GetGIWorld()->Layout() });
		if (recentered || forceFullClear)
		{
			VansAmbientSkyCachePushConstants clearPush{};
			clearPush.control = glm::uvec4(0u, 1u, 0u, 0u);
			// A disjoint previous grid makes the existing kernel clear every cell
			// when a failed submit invalidated the cache.
			clearPush.previousOriginAndSpacing = glm::vec4(
				forceFullClear ? manager->m_AmbientSkyCache.origin + cacheSize : previousOrigin,
				spacing);
			computeCmd.DispatchCompute(*manager->m_AmbientSkyCache.shader,
				(gridX * gridY * gridZ + 63u) / 64u, 1u, 1u,
				{ m_Scene->GetGlobalDescriptorSet(), cacheSet, rayTracingContext.GetGIWorld()->Descriptor() },
				&clearPush, sizeof(clearPush));
            m_RecordedGIConsumerWork.ambientSky.clearTestCells += gridX * gridY * gridZ;
			RecordShaderWriteToReadMemoryDependency(computeCmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
		}

		const uint32_t frameOffset = manager->m_AmbientSkyCache.frameOffset;
		manager->m_AmbientSkyCache.frameOffset = (frameOffset + cellQueries) % (gridX * gridY * gridZ);
		if (!manager->m_SSGI.history.HasHistory())
		{
			VANS_LOG("[AmbientSkyCache] update cells=" << cellQueries << " giTraces=" << (cellQueries * 6u)
				<< " dispatchGroups=" << ((cellQueries + 63u) / 64u));
		}
		VansAmbientSkyCachePushConstants updatePush{};
		updatePush.control = glm::uvec4(frameOffset, 0u, 0u, 0u);
		computeCmd.DispatchCompute(*manager->m_AmbientSkyCache.shader,
			(cellQueries + 63u) / 64u, 1u, 1u,
			{ m_Scene->GetGlobalDescriptorSet(), cacheSet, rayTracingContext.GetGIWorld()->Descriptor() },
			&updatePush, sizeof(updatePush));
        m_RecordedGIConsumerWork.ambientSky.updatedCells += cellQueries;
		RecordShaderWriteToReadMemoryDependency(computeCmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
	}

	void VansVKDevice::UpdateGIData(VansRenderPassManager* renderPassManager, VansVKCommandBuffer& computeCmd)
	{
		UpdateGIDataDescriptorSets(renderPassManager);
		const uint32_t frameSlot = GetFrameResourceSlot();
		VansMaterialManager* manager = m_Scene->GetMaterialManager();
		if (manager == nullptr || frameSlot >= m_GIDataDescSetGeneration.size() ||
			!IsFeatureDescriptorCurrent(m_GIDataDescSetGeneration[frameSlot]) ||
			m_GIDataGBufferTargetSlot[frameSlot] != GetCurrentGBufferTargetSlot())
			return;
		if (m_GIDataReceiverWriteBuffer[frameSlot] != manager->m_GIReceiverVisibility.WriteBuffer().GetNativeBuffer())
			throw std::logic_error("GI consumer descriptors have a stale receiver visibility buffer");

		if (manager->m_SSGI.shader == nullptr ||
			manager->m_SSGI.probeCacheShader == nullptr ||
			manager->m_SSGI.temporalShader == nullptr ||
			manager->m_SSGI.atrousShader == nullptr)
		{
			return;
		}

        // Cache trace 和 Temporal 必须读取同一帧历史与 jitter；在两者之前统一上传。
        const glm::vec2 jitterDelta = m_TemporalReprojectionJitterUV;
        const auto temporalData = manager->m_SSGI.history.PrepareFrame(m_RenderWidth,m_RenderHeight,jitterDelta,
            rayTracingContext.GetAcceptedProbeLightingSlot());
        manager->m_SSGI.RecordLightingHistory(computeCmd,frameSlot,temporalData,rayTracingContext.GetProbeLightingFeedback());
        manager->m_SSGI.BeginDirectionalStats(frameSlot,GetFrameRecordingSerial());

		const VkCommandBuffer commandBuffer = computeCmd.GetVKCommandBuffer();
		const Vans::VansGpuQueueLane queueLane = m_AsyncComputeEnabled
			? Vans::VansGpuQueueLane::Compute
			: Vans::VansGpuQueueLane::Graphics;
		UpdateGIReceiverVisibility(computeCmd, jitterDelta);
		{
			VANS_GPU_SCOPE_LANE(commandBuffer, GIProfileScope(GICostStage::ScreenTrace), queueLane);
			UpdateSSGIProbeCache(renderPassManager, computeCmd);
		}

		RecordShaderWriteToReadMemoryDependency(
			computeCmd,
			VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
			VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);

		{
			VANS_GPU_SCOPE_LANE(commandBuffer, GIProfileScope(GICostStage::ScreenReconstruct), queueLane);
			UpdateSSGI(renderPassManager, computeCmd);
		}

		RecordShaderWriteToReadMemoryDependency(
			computeCmd,
			VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
			VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);

		{
			VANS_GPU_SCOPE_LANE(commandBuffer, GIProfileScope(GICostStage::ScreenTemporal), queueLane);
			TemporalFilterSSGI(renderPassManager, computeCmd);
		}

		RecordShaderWriteToReadMemoryDependency(
			computeCmd,
			VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
			VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);

		AtrousFilterSSGI(renderPassManager, computeCmd);
        if(manager->m_SSGI.directional)
        {
            VkMemoryBarrier statsReady{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            statsReady.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;statsReady.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
            computeCmd.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_HOST_BIT,{statsReady});
        }
		RecordShaderWriteToReadMemoryDependency(
			computeCmd,
			VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
			VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
	}

	void VansVKDevice::UpdateTileLightBuildSets()
	{
		VansMaterialManager* manager = m_Scene->GetMaterialManager();
		if (IsFeatureDescriptorCurrent(m_TileLightBuildDescSetGeneration)) return;
		if (manager->m_TileLightBuildDescriptorSets.size() != manager->m_TileLightFrames.size()) return;
		auto* desc = VansVKDescriptorManager::GetInstance();
		desc->BeginDescriptorUpdate();
		for (std::size_t slot = 0; slot < manager->m_TileLightFrames.size(); ++slot)
		{
			const auto& frame = manager->m_TileLightFrames[slot];
			const VkDescriptorSet set = manager->m_TileLightBuildDescriptorSets[slot];
			desc->WriteBufferDescriptor(set, TILE_BUILD_BINDING_GRID, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
				{{ frame.header.GetNativeBuffer(), 0, frame.header.GetBufferSize() }});
			desc->WriteBufferDescriptor(set, TILE_BUILD_BINDING_INDICES, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
				{{ frame.indices.GetNativeBuffer(), 0, frame.indices.GetBufferSize() }});
			desc->WriteBufferDescriptor(set, TILE_BUILD_BINDING_PROJECTED_LIGHTS, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
				{{ frame.projectedLights.GetNativeBuffer(), 0, frame.projectedLights.GetBufferSize() }});
			desc->WriteBufferDescriptor(set, TILE_BUILD_BINDING_PARAMS, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
				{{ manager->m_TileLightBuildParamsCBBuffer.GetNativeBuffer(), 0,
					manager->m_TileLightBuildParamsCBBuffer.GetBufferSize() }});
		}
		desc->CommitDescriptorUpdates();
		MarkFeatureDescriptorCurrent(m_TileLightBuildDescSetGeneration);
	}

	void VansVKDevice::BuildTileLightLists(VansVKCommandBuffer& cmd)
	{
		UpdateTileLightBuildSets();
		VansMaterialManager* manager = m_Scene->GetMaterialManager();
		if (manager->m_TileLightBuildShader == nullptr) return;
		const std::uint32_t frameSlot = GetFrameResourceSlot();
		if (manager->m_TileLightGridX == 0 || manager->m_TileLightGridY == 0 ||
			frameSlot >= manager->m_TileLightBuildDescriptorSets.size()) return;
		uint32_t groupsX = (manager->m_TileLightGridX + 7) / 8;
		uint32_t groupsY = (manager->m_TileLightGridY + 7) / 8;
		cmd.EnsureComputeShader(*manager->m_TileLightBuildShader, { m_Scene->GetGlobalDescriptorSetLayout(), manager->m_TileLightBuildSetLayout });
		const std::vector<VkDescriptorSet> sets{ m_Scene->GetGlobalDescriptorSet(), manager->m_TileLightBuildDescriptorSets[frameSlot] };
		constexpr uint32_t largestLightCapacity = std::max({LIGHT_MAX_POINT_COUNT, LIGHT_MAX_SPOT_COUNT, LIGHT_MAX_RECT_COUNT});
		constexpr uint32_t projectionGroups = (largestLightCapacity + TILE_LIGHT_PROJECTION_GROUP_SIZE - 1)
			/ TILE_LIGHT_PROJECTION_GROUP_SIZE;
		const uint32_t projectLights = 1u;
		cmd.DispatchCompute(*manager->m_TileLightBuildShader, projectionGroups, 1, 1, sets,
			&projectLights, sizeof(projectLights));
		RecordShaderWriteToReadMemoryDependency(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
			VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);

		const uint32_t buildLists = 0u;
		cmd.DispatchCompute(*manager->m_TileLightBuildShader, groupsX, groupsY, 1, sets,
			&buildLists, sizeof(buildLists));
		// 计算队列只声明本队列的读阶段；Deferred 的跨队列读取由 semaphore 保证。
		RecordShaderWriteToReadMemoryDependency(
			cmd,
			VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
			VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | (m_AsyncComputeEnabled?0u:VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT));
	}

	void VansVKDevice::UploadPostProcessProfileIfDirty()
	{
		if (m_Scene == nullptr) return;
		VansMaterialManager* manager = m_Scene->GetMaterialManager();
		if (manager == nullptr) return;

		const VansRenderPostProcessFrameData& frame =
			m_CurrentRenderSceneSnapshot.postProcess;
		if (!frame.prepared) return;
		const std::uint32_t frameSlot = GetFrameResourceSlot();
		manager->m_PostProcessParamsCBBuffer[frameSlot].SetBufferData(
			&frame.params, 0, sizeof(frame.params));
		manager->m_ExposureAdaptParamsCBBuffer[frameSlot].SetBufferData(
			&frame.exposure, 0, sizeof(frame.exposure));
		manager->m_DepthOfFieldParamsCBBuffer[frameSlot].SetBufferData(
			&frame.depthOfField, 0, sizeof(frame.depthOfField));

		if (frame.staticParametersDirty)
		{
			manager->m_BloomShapeParamsCBBuffer.SetBufferData(
				&frame.bloomShape, 0, sizeof(frame.bloomShape));
			manager->m_BloomParamsCBBuffer.SetBufferData(
				&frame.bloom, 0, sizeof(frame.bloom));
			m_PPBloomDescSetGeneration = 0;
		}
	}

	void VansVKDevice::UpdateExposureDescriptorSets(VansRenderPassManager* renderPassManager)
	{
		const std::uint32_t frameSlot = GetFrameResourceSlot();
		if (IsFeatureDescriptorCurrent(m_PPExposureDescSetGeneration[frameSlot])) return;
		VansMaterialManager* manager = m_Scene->GetMaterialManager();
		if (frameSlot >= manager->m_ExposureLuminanceDescriptorSets.size()
			|| frameSlot >= manager->m_ExposureAdaptDescriptorSets.size()) return;
		const VkDescriptorSet luminanceSet = manager->m_ExposureLuminanceDescriptorSets[frameSlot];
		const VkDescriptorSet adaptSet = manager->m_ExposureAdaptDescriptorSets[frameSlot];

		VansTexture* luminance = manager->GetRuntimeRenderTexture(VansMaterialManager::RT_EXPOSURE_LUMINANCE);
		VansTexture* exposure = manager->GetRuntimeRenderTexture(VansMaterialManager::RT_EXPOSURE_CURRENT);
		VansTexture* upscalerExposure = manager->GetRuntimeRenderTexture(
			VansMaterialManager::RT_UPSCALER_EXPOSURE);
		if (luminance == nullptr || exposure == nullptr || upscalerExposure == nullptr) return;

		auto& sceneColor = renderPassManager->GetColor();
		auto* desc = VansVKDescriptorManager::GetInstance();
		desc->BeginDescriptorUpdate();
		desc->WriteImageDescriptor(
			luminanceSet,
			EXPOSURE_LUM_BINDING_SRC_COLOR,
			VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
			{{ sceneColor.GetSampler(), sceneColor.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }});
		desc->WriteImageDescriptor(
			luminanceSet,
			EXPOSURE_LUM_BINDING_LUM_OUT,
			VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
			{{ luminance->GetImage().GetSampler(), luminance->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL }});
		desc->CommitDescriptorUpdates();

		desc->BeginDescriptorUpdate();
		desc->WriteImageDescriptor(
			adaptSet,
			EXPOSURE_ADAPT_BINDING_LUM_IN,
			VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
			{{ luminance->GetImage().GetSampler(), luminance->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL }});
		desc->WriteImageDescriptor(
			adaptSet,
			EXPOSURE_ADAPT_BINDING_EXP_OUT,
			VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
			{{ exposure->GetImage().GetSampler(), exposure->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL }});
		desc->WriteBufferDescriptor(
			adaptSet,
			EXPOSURE_ADAPT_BINDING_PARAMS,
			VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
			{{ manager->m_ExposureAdaptParamsCBBuffer[frameSlot].GetNativeBuffer(), 0,
			   manager->m_ExposureAdaptParamsCBBuffer[frameSlot].GetBufferSize() }});
		desc->WriteImageDescriptor(
			adaptSet,
			EXPOSURE_ADAPT_BINDING_FSR_EXP_OUT,
			VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
			{{ upscalerExposure->GetImage().GetSampler(), upscalerExposure->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL }});
		desc->CommitDescriptorUpdates();
		MarkFeatureDescriptorCurrent(m_PPExposureDescSetGeneration[frameSlot]);
	}

	void VansVKDevice::UpdateExposure(
		VansRenderPassManager* renderPassManager,
		VansVKCommandBuffer& computeCmd)
	{
		VANS_GPU_SCOPE(computeCmd.GetVKCommandBuffer(), "Exposure");
		VansMaterialManager* manager = m_Scene->GetMaterialManager();
		UpdateExposureDescriptorSets(renderPassManager);
		const std::uint32_t frameSlot = GetFrameResourceSlot();
		if (manager->m_ExposureAdaptShader == nullptr
			|| frameSlot >= manager->m_ExposureLuminanceDescriptorSets.size()
			|| frameSlot >= manager->m_ExposureAdaptDescriptorSets.size()) return;

		if (m_CurrentRenderSceneSnapshot.postProcess.enableAutoExposure)
		{
			if (manager->m_ExposureLuminanceShader == nullptr) return;
			computeCmd.EnsureComputeShader(
				*manager->m_ExposureLuminanceShader,
				{ m_Scene->GetGlobalDescriptorSetLayout(), manager->m_ExposureLuminanceSetLayout });
			computeCmd.DispatchCompute(
				*manager->m_ExposureLuminanceShader,
				8, 8, 1,
				{ m_Scene->GetGlobalDescriptorSet(), manager->m_ExposureLuminanceDescriptorSets[frameSlot] });
			RecordShaderWriteToReadMemoryDependency(
				computeCmd,
				VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
				VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
		}

		computeCmd.EnsureComputeShader(
			*manager->m_ExposureAdaptShader,
			{ m_Scene->GetGlobalDescriptorSetLayout(), manager->m_ExposureAdaptSetLayout });
		computeCmd.DispatchCompute(
			*manager->m_ExposureAdaptShader,
			1, 1, 1,
			{ m_Scene->GetGlobalDescriptorSet(), manager->m_ExposureAdaptDescriptorSets[frameSlot] });
	}

	bool VansVKDevice::UpdateDepthOfFieldDescriptorSets(VansRenderPassManager* renderPassManager)
	{
		if (renderPassManager == nullptr || m_Scene == nullptr ||
			GetCurrentGBufferTargetSlot() >= renderPassManager->GetGBufferFrameTargetCount())
			return false;
		VansMaterialManager* manager = m_Scene->GetMaterialManager();
		const std::uint32_t frameSlot = GetFrameResourceSlot();
		if (manager == nullptr ||
			manager->m_DepthOfFieldDescriptorSets.size() != VansCommandRecordingConfig::MaximumFramesInFlight ||
			frameSlot >= manager->m_DepthOfFieldParamsCBBuffer.size())
			return false;

		VansTexture* dofResult = manager->GetRuntimeRenderTexture(VansMaterialManager::RT_DOF_RESULT);
		if (dofResult == nullptr) return false;

		auto& sceneColor = renderPassManager->GetColor();
		auto& gbuffer2 = renderPassManager->GetGbuffer2(GetCurrentGBufferTargetSlot());
		if (gbuffer2.GetImageView() == VK_NULL_HANDLE ||
			manager->m_DepthOfFieldParamsCBBuffer[frameSlot].GetNativeBuffer() == VK_NULL_HANDLE)
			return false;
		if (IsFeatureDescriptorCurrent(m_PPDepthOfFieldDescSetGeneration[frameSlot]) &&
			m_DepthOfFieldGBufferViews[frameSlot] == gbuffer2.GetImageView())
			return true;
		auto* desc = VansVKDescriptorManager::GetInstance();
		if (desc == nullptr) return false;
		desc->BeginDescriptorUpdate();
		desc->WriteImageDescriptor(
			manager->m_DepthOfFieldDescriptorSets[frameSlot],
			DOF_BINDING_SRC_COLOR,
			VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
			{{ sceneColor.GetSampler(), sceneColor.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }});
		desc->WriteImageDescriptor(
			manager->m_DepthOfFieldDescriptorSets[frameSlot],
			DOF_BINDING_GBUFFER2,
			VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
			{{ gbuffer2.GetSampler(), gbuffer2.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }});
		desc->WriteImageDescriptor(
			manager->m_DepthOfFieldDescriptorSets[frameSlot],
			DOF_BINDING_DST_COLOR,
			VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
			{{ dofResult->GetImage().GetSampler(), dofResult->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL }});
		desc->WriteBufferDescriptor(
			manager->m_DepthOfFieldDescriptorSets[frameSlot],
			DOF_BINDING_PARAMS,
			VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
			{{ manager->m_DepthOfFieldParamsCBBuffer[frameSlot].GetNativeBuffer(), 0,
			   manager->m_DepthOfFieldParamsCBBuffer[frameSlot].GetBufferSize() }});
		desc->CommitDescriptorUpdates();
		MarkFeatureDescriptorCurrent(m_PPDepthOfFieldDescSetGeneration[frameSlot]);
		m_DepthOfFieldGBufferViews[frameSlot] = gbuffer2.GetImageView();
		return true;
	}

	void VansVKDevice::UpdateDepthOfField(
		VansRenderPassManager* renderPassManager,
		VansVKCommandBuffer& computeCmd)
	{
		VansMaterialManager* manager = m_Scene->GetMaterialManager();
		if (!m_CurrentRenderSceneSnapshot.postProcess.enableDepthOfField) return;
		VANS_GPU_SCOPE(computeCmd.GetVKCommandBuffer(), "Depth Of Field");
		if (!UpdateDepthOfFieldDescriptorSets(renderPassManager)) return;
		if (manager->m_DepthOfFieldShader == nullptr
			|| manager->m_DepthOfFieldDescriptorSets.size() != VansCommandRecordingConfig::MaximumFramesInFlight) return;

		const uint32_t groupsX = (std::max)(m_RenderWidth + 7, 8u) / 8u;
		const uint32_t groupsY = (std::max)(m_RenderHeight + 7, 8u) / 8u;
		computeCmd.EnsureComputeShader(
			*manager->m_DepthOfFieldShader,
			{ m_Scene->GetGlobalDescriptorSetLayout(), manager->m_DepthOfFieldSetLayout });
		computeCmd.DispatchCompute(
			*manager->m_DepthOfFieldShader,
			groupsX, groupsY, 1,
			{ m_Scene->GetGlobalDescriptorSet(), manager->m_DepthOfFieldDescriptorSets[GetFrameResourceSlot()] });
		RecordShaderWriteToReadMemoryDependency(
			computeCmd,
			VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
			VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
	}

	void VansVKDevice::UpdateBloomDescriptorSets(VansRenderPassManager* renderPassManager)
	{
		if (IsFeatureDescriptorCurrent(m_PPBloomDescSetGeneration)) return;
		VansMaterialManager* manager = m_Scene->GetMaterialManager();
		if (manager->m_BloomPrefilterDescriptorSets.empty() || manager->m_BloomDownsampleDescriptorSets.size() < 4 || manager->m_BloomUpsampleDescriptorSets.size() < 4) return;
		VansTexture* prefilter = manager->GetRuntimeRenderTexture(VansMaterialManager::RT_BLOOM_PREFILTER);
		VansTexture* mip0 = manager->GetRuntimeRenderTexture(VansMaterialManager::RT_BLOOM_MIP0);
		VansTexture* mip1 = manager->GetRuntimeRenderTexture(VansMaterialManager::RT_BLOOM_MIP1);
		VansTexture* mip2 = manager->GetRuntimeRenderTexture(VansMaterialManager::RT_BLOOM_MIP2);
		VansTexture* mip3 = manager->GetRuntimeRenderTexture(VansMaterialManager::RT_BLOOM_MIP3);
		VansTexture* upMip0 = manager->GetRuntimeRenderTexture(VansMaterialManager::RT_BLOOM_UP_MIP0);
		VansTexture* upMip1 = manager->GetRuntimeRenderTexture(VansMaterialManager::RT_BLOOM_UP_MIP1);
		VansTexture* upMip2 = manager->GetRuntimeRenderTexture(VansMaterialManager::RT_BLOOM_UP_MIP2);
		VansTexture* base = manager->GetRuntimeRenderTexture(VansMaterialManager::RT_BLOOM_BASE);
		VansTexture* result = manager->GetRuntimeRenderTexture(VansMaterialManager::RT_BLOOM_RESULT);
		VansTexture* dofResult = manager->GetRuntimeRenderTexture(VansMaterialManager::RT_DOF_RESULT);
		if (!prefilter || !mip0 || !mip1 || !mip2 || !mip3 || !upMip0 || !upMip1 || !upMip2 || !result) return;
		const bool hasShapeFinalize =
			manager->m_BloomShapeShader != nullptr &&
			!manager->m_BloomShapeDescriptorSets.empty() &&
			base != nullptr;
		auto& sceneColor = renderPassManager->GetColor();
		const bool useDOFSource =
			m_CurrentRenderSceneSnapshot.postProcess.enableDepthOfField &&
			dofResult != nullptr;
		auto* desc = VansVKDescriptorManager::GetInstance();
		desc->BeginDescriptorUpdate();
		if (useDOFSource)
		{
			desc->WriteImageDescriptor(
				manager->m_BloomPrefilterDescriptorSets[0],
				BLOOM_PREFILTER_BINDING_SRC,
				VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
				{{ dofResult->GetImage().GetSampler(), dofResult->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL }});
		}
		else
		{
			desc->WriteImageDescriptor(
				manager->m_BloomPrefilterDescriptorSets[0],
				BLOOM_PREFILTER_BINDING_SRC,
				VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
				{{ sceneColor.GetSampler(), sceneColor.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }});
		}
		desc->WriteImageDescriptor(manager->m_BloomPrefilterDescriptorSets[0], BLOOM_PREFILTER_BINDING_DST, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, {{ prefilter->GetImage().GetSampler(), prefilter->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL }});
		desc->WriteBufferDescriptor(manager->m_BloomPrefilterDescriptorSets[0], BLOOM_PREFILTER_BINDING_PARAMS, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, {{ manager->m_BloomParamsCBBuffer.GetNativeBuffer(), 0, manager->m_BloomParamsCBBuffer.GetBufferSize() }});
		desc->CommitDescriptorUpdates();
		VansTexture* dsInputs[4] = { prefilter, mip0, mip1, mip2 };
		VansTexture* dsOutputs[4] = { mip0, mip1, mip2, mip3 };
		for (int i = 0; i < 4; ++i)
		{
			desc->BeginDescriptorUpdate();
			desc->WriteImageDescriptor(manager->m_BloomDownsampleDescriptorSets[i], BLOOM_DOWNSAMPLE_BINDING_SRC, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, {{ dsInputs[i]->GetImage().GetSampler(), dsInputs[i]->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL }});
			desc->WriteImageDescriptor(manager->m_BloomDownsampleDescriptorSets[i], BLOOM_DOWNSAMPLE_BINDING_DST, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, {{ dsOutputs[i]->GetImage().GetSampler(), dsOutputs[i]->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL }});
			desc->CommitDescriptorUpdates();
		}
		VansTexture* usLo[4] = { mip3, upMip2, upMip1, upMip0 };
		VansTexture* usHi[4] = { mip2, mip1, mip0, prefilter };
		VansTexture* usDst[4] = { upMip2, upMip1, upMip0, hasShapeFinalize ? base : result };
		for (int i = 0; i < 4; ++i)
		{
			desc->BeginDescriptorUpdate();
			desc->WriteImageDescriptor(manager->m_BloomUpsampleDescriptorSets[i], BLOOM_UPSAMPLE_BINDING_SRC_LO, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, {{ usLo[i]->GetImage().GetSampler(), usLo[i]->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL }});
			desc->WriteImageDescriptor(manager->m_BloomUpsampleDescriptorSets[i], BLOOM_UPSAMPLE_BINDING_SRC_HI, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, {{ usHi[i]->GetImage().GetSampler(), usHi[i]->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL }});
			desc->WriteImageDescriptor(manager->m_BloomUpsampleDescriptorSets[i], BLOOM_UPSAMPLE_BINDING_DST, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, {{ usDst[i]->GetImage().GetSampler(), usDst[i]->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL }});
			desc->WriteBufferDescriptor(manager->m_BloomUpsampleDescriptorSets[i], BLOOM_UPSAMPLE_BINDING_PARAMS, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, {{ manager->m_BloomParamsCBBuffer.GetNativeBuffer(), 0, manager->m_BloomParamsCBBuffer.GetBufferSize() }});
			desc->CommitDescriptorUpdates();
		}
		MarkFeatureDescriptorCurrent(m_PPBloomDescSetGeneration);
	}

	void VansVKDevice::UpdateBloomShapeDescriptorSets()
	{
		if (IsFeatureDescriptorCurrent(m_PPBloomShapeDescSetGeneration)) return;
		VansMaterialManager* manager = m_Scene->GetMaterialManager();
		if (manager->m_BloomShapeDescriptorSets.empty()) return;

		VansTexture* base = manager->GetRuntimeRenderTexture(VansMaterialManager::RT_BLOOM_BASE);
		VansTexture* result = manager->GetRuntimeRenderTexture(VansMaterialManager::RT_BLOOM_RESULT);
		if (base == nullptr || result == nullptr) return;

		auto* desc = VansVKDescriptorManager::GetInstance();
		desc->BeginDescriptorUpdate();
		desc->WriteImageDescriptor(
			manager->m_BloomShapeDescriptorSets[0],
			BLOOM_SHAPE_BINDING_SRC,
			VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
			{{ base->GetImage().GetSampler(), base->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL }});
		desc->WriteImageDescriptor(
			manager->m_BloomShapeDescriptorSets[0],
			BLOOM_SHAPE_BINDING_DST,
			VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
			{{ result->GetImage().GetSampler(), result->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL }});
		desc->WriteBufferDescriptor(
			manager->m_BloomShapeDescriptorSets[0],
			BLOOM_SHAPE_BINDING_PARAMS,
			VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
			{{ manager->m_BloomShapeParamsCBBuffer.GetNativeBuffer(), 0,
			   manager->m_BloomShapeParamsCBBuffer.GetBufferSize() }});
		desc->CommitDescriptorUpdates();
		MarkFeatureDescriptorCurrent(m_PPBloomShapeDescSetGeneration);
	}

	void VansVKDevice::UpdateBloom(VansRenderPassManager* renderPassManager, VansVKCommandBuffer& computeCmd)
	{
		VansMaterialManager* manager = m_Scene->GetMaterialManager();
		if (!m_CurrentRenderSceneSnapshot.postProcess.enableBloom) return;
		VANS_GPU_SCOPE(computeCmd.GetVKCommandBuffer(), "Bloom");
		UpdateBloomDescriptorSets(renderPassManager);
		if (manager->m_BloomPrefilterShader == nullptr || manager->m_BloomDownsampleShader == nullptr || manager->m_BloomUpsampleShader == nullptr) return;
		const uint32_t w2 = (std::max)(m_RenderWidth / 2, 1u), h2 = (std::max)(m_RenderHeight / 2, 1u);
		const uint32_t w4 = (std::max)(m_RenderWidth / 4, 1u), h4 = (std::max)(m_RenderHeight / 4, 1u);
		const uint32_t w8 = (std::max)(m_RenderWidth / 8, 1u), h8 = (std::max)(m_RenderHeight / 8, 1u);
		const uint32_t w16 = (std::max)(m_RenderWidth / 16, 1u), h16 = (std::max)(m_RenderHeight / 16, 1u);
		auto groups = [](uint32_t n) { return (n + 7) / 8; };
		auto barrier = [&]() { RecordShaderWriteToReadMemoryDependency(computeCmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT); };
		computeCmd.EnsureComputeShader(*manager->m_BloomPrefilterShader, { m_Scene->GetGlobalDescriptorSetLayout(), manager->m_BloomPrefilterSetLayout });
		computeCmd.DispatchCompute(*manager->m_BloomPrefilterShader, groups(w2), groups(h2), 1, { m_Scene->GetGlobalDescriptorSet(), manager->m_BloomPrefilterDescriptorSets[0] });
		barrier();
		computeCmd.EnsureComputeShader(*manager->m_BloomDownsampleShader, { m_Scene->GetGlobalDescriptorSetLayout(), manager->m_BloomDownsampleSetLayout });
		uint32_t dsW[4] = { w2, w4, w8, w16 };
		uint32_t dsH[4] = { h2, h4, h8, h16 };
		for (int i = 0; i < 4; ++i)
		{
			computeCmd.DispatchCompute(*manager->m_BloomDownsampleShader, groups(dsW[i]), groups(dsH[i]), 1, { m_Scene->GetGlobalDescriptorSet(), manager->m_BloomDownsampleDescriptorSets[i] });
			barrier();
		}
		computeCmd.EnsureComputeShader(*manager->m_BloomUpsampleShader, { m_Scene->GetGlobalDescriptorSetLayout(), manager->m_BloomUpsampleSetLayout });
		uint32_t usW[4] = { w8, w4, w2, w2 };
		uint32_t usH[4] = { h8, h4, h2, h2 };
		for (int i = 0; i < 4; ++i)
		{
			computeCmd.DispatchCompute(*manager->m_BloomUpsampleShader, groups(usW[i]), groups(usH[i]), 1, { m_Scene->GetGlobalDescriptorSet(), manager->m_BloomUpsampleDescriptorSets[i] });
			barrier();
		}

		if (manager->m_BloomShapeShader != nullptr && !manager->m_BloomShapeDescriptorSets.empty())
		{
			VansTexture* base = manager->GetRuntimeRenderTexture(VansMaterialManager::RT_BLOOM_BASE);
			VansTexture* result = manager->GetRuntimeRenderTexture(VansMaterialManager::RT_BLOOM_RESULT);
			if (base != nullptr && result != nullptr)
			{
				UpdateBloomShapeDescriptorSets();
				computeCmd.EnsureComputeShader(
					*manager->m_BloomShapeShader,
					{ m_Scene->GetGlobalDescriptorSetLayout(), manager->m_BloomShapeSetLayout });
				computeCmd.DispatchCompute(
					*manager->m_BloomShapeShader,
					groups(w2), groups(h2), 1,
					{ m_Scene->GetGlobalDescriptorSet(), manager->m_BloomShapeDescriptorSets[0] });
				barrier();
			}
		}
	}

} // namespace VansGraphics


namespace
{
void GIReceiverComputeDependency(VansGraphics::VansVKCommandBuffer& command)
{
    VkMemoryBarrier memory{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    memory.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT;
    memory.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
        VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, {memory});
}
// 把历史真实世界锚点映射到当前屏幕格，供 Prepare 验证与复用。
void RecordGIReceiverStableAnchors(VansGraphics::VansVKCommandBuffer& command,
    VansGraphics::VansVKGIReceiverVisibility& receiver, VkDescriptorSetLayout globalLayout,
    VkDescriptorSet globalSet, VkDescriptorSet receiverSet,
    const glm::uvec4& frame, const glm::mat4& viewProjection,
    VansGraphics::VansGIReceiverFrameWork& work)
{
    struct alignas(16) Params { glm::uvec4 frame; glm::mat4 viewProjection; };
    const Params params{frame, viewProjection};
    command.EnsureComputeShader(*receiver.reprojectShader, {globalLayout, receiver.layout});
    command.DispatchCompute(*receiver.reprojectShader, (frame.x * frame.y + 63u) / 64u, 1, 1,
        {globalSet, receiverSet}, &params, sizeof(params));
    work.stableAnchors += uint64_t(frame.x) * frame.y;
    GIReceiverComputeDependency(command);
}
// 只有已发布几何发生变化时才撤销受影响的可见性证据。
void RecordGIReceiverInvalidation(VansGraphics::VansVKCommandBuffer& command,
    VansGraphics::VansVKGIReceiverVisibility& receiver, VkDescriptorSetLayout globalLayout,
    VkDescriptorSet globalSet, VkDescriptorSet receiverSet, const glm::uvec4& frame,
    const VansGraphics::VansGIReceiverInvalidation& invalidation, VansGraphics::VansGIReceiverFrameWork& work)
{
    struct alignas(16) Params { glm::uvec4 frame; VansGraphics::VansGIReceiverInvalidation invalidation; };
    static_assert(sizeof(Params) == 96);
    const Params params{frame, invalidation};
    const uint32_t records = frame.x * frame.y +
        (receiver.alternateShader ? VansGraphics::VansGIReceiverVisibility::AlternateRecords : 0u);
    command.EnsureComputeShader(*receiver.invalidateShader, {globalLayout, receiver.layout});
    command.DispatchCompute(*receiver.invalidateShader, (records + 63u) / 64u,
        1, 1, {globalSet, receiverSet}, &params, sizeof(params));
    work.invalidatedAnchors += records;
    GIReceiverComputeDependency(command);
}
}

void VansGraphics::VansVKDevice::UpdateGIReceiverBias(VansVKCommandBuffer& command, bool measure)
{
    auto* manager = m_Scene ? m_Scene->GetMaterialManager() : nullptr;
    if (!manager || manager->m_GIReceiverVisibility.bias.GetNativeBuffer() == VK_NULL_HANDLE) return;
    auto& receiver = manager->m_GIReceiverVisibility;
    auto& work = m_RecordedGIConsumerWork.receiver;
    const uint64_t serial = GetFrameRecordingSerial();
    if (m_GIReceiverBiasFrameRecorded && m_GIReceiverBiasRecordingSerial != serial)
        throw std::logic_error("GI receiver bias recording crossed frame identities");
    if (!m_GIReceiverBiasFrameRecorded)
    {
        // Shared physical bias storage: old readers must finish before this transfer write.
        VkMemoryBarrier clearReady{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        clearReady.srcAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
        clearReady.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR |
            VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT, {clearReady});
        command.FillBuffer(receiver.bias.GetNativeBuffer(), 0, 16, 0u);
        work.clearBytes += 16u;
        m_GIReceiverBiasFrameRecorded = true;
        m_GIReceiverBiasRecordingSerial = serial;
        GIReceiverComputeDependency(command);
    }
    if (!measure || m_GIReceiverBiasMeasured) return;
    m_GIReceiverBiasMeasured = true;
    if (!receiver.enabled || !rayTracingContext.IsReady()) return;
    UpdateGIReceiverDescriptorSet();
    const uint32_t width = (m_RenderWidth + 3u) / 4u, height = (m_RenderHeight + 3u) / 4u;
    VANS_GPU_SCOPE_LANE(command.GetVKCommandBuffer(), "DDGI.ReceiverBias",
        (m_AsyncComputeEnabled ? Vans::VansGpuQueueLane::Compute : Vans::VansGpuQueueLane::Graphics));
    VkMemoryBarrier inputsReady{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    inputsReady.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_HOST_WRITE_BIT;
    inputsReady.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
        VK_PIPELINE_STAGE_HOST_BIT,
        VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, {inputsReady});
    if (!rayTracingContext.DispatchReceiverBias(this, command, m_Scene, receiver.layout,
        receiver.sets[GetFrameResourceSlot()], width, height, work))
        throw std::runtime_error("GI receiver bias pipeline is unavailable");
    GIReceiverComputeDependency(command);
}

void VansGraphics::VansVKDevice::UpdateGIReceiverVisibility(VansVKCommandBuffer& command, const glm::vec2& jitterDelta)
{
    auto* manager = m_Scene->GetMaterialManager();
    auto& receiver = manager->m_GIReceiverVisibility;
    if (!receiver.prepareShader || receiver.sets.size() <= GetFrameResourceSlot()) return;
    UpdateGIReceiverDescriptorSet();
    const VkDescriptorSet receiverSet = receiver.sets[GetFrameResourceSlot()];
    // 启动时的诊断关闭使用已清零的 header，连预计算和历史拷贝也跳过，便于测量真实增量。
    if (!receiver.enabled) return;
    auto& work = m_RecordedGIConsumerWork.receiver;
    uint32_t worldRegions = 0;
    for (uint32_t index = 0; index < rayTracingContext.GetGIRegionCount(); ++index)
        if (rayTracingContext.GetGIRegionResolved(index)->worldOnly) worldRegions |= 1u << index;
    const auto invalidation = receiver.state.PrepareGeometry(
        m_Scene->GetRayTracingGeometryRevision(), rayTracingContext.GetWorldQueryPublication(), worldRegions);
    // 从第一次可能改写历史之前登记，录制中途失败也必须执行提交失败闭环。
    m_GIReceiverVisibilityFrameRecorded = true;
    const uint32_t width = (m_RenderWidth + 3u) / 4u, height = (m_RenderHeight + 3u) / 4u;
    struct alignas(16) Params { glm::uvec4 frame; glm::vec4 jitter; };
    static_assert(sizeof(Params) == 32);
    const Params params{glm::uvec4(width, height, receiver.state.frame, receiver.enabled && rayTracingContext.IsReady()),
        // Only demote stable-surface misses when geometry is unchanged. A changed
        // occluder retains the original urgent scheduling without invalidating SSGI.
        glm::vec4(jitterDelta, manager->m_SSGI.history.HasHistory() && !invalidation.Any() ? 1.0f : 0.0f,
            float(manager->m_SSGI.history.WriteIndex() ^ 1u))};
    auto barrier = [&command](VkPipelineStageFlags source, VkPipelineStageFlags destination, VkAccessFlags read, VkAccessFlags write)
    {
        VkMemoryBarrier memory{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        memory.srcAccessMask = read; memory.dstAccessMask = write;
        command.PipelineBarrier(source, destination, {memory});
    };
    const auto handle = command.GetVKCommandBuffer();
    VANS_GPU_SCOPE_LANE(handle, GIProfileScope(GICostStage::Receiver),
        (m_AsyncComputeEnabled ? Vans::VansGpuQueueLane::Compute : Vans::VansGpuQueueLane::Graphics));
    // 同一 compute queue 上按 Prepare -> RT -> Cache 消费顺序执行，无 CPU 回读或新增提交等待。
    {
        VANS_GPU_SCOPE_LANE(handle, "DDGI.ReceiverVisibilityPrepare", (m_AsyncComputeEnabled ? Vans::VansGpuQueueLane::Compute : Vans::VansGpuQueueLane::Graphics));
        barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR | VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT |
            VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
        command.FillBuffer(receiver.work.GetNativeBuffer(), 0, 16, 0u);
        command.FillBuffer(receiver.work.GetNativeBuffer(), 16, VansGIReceiverVisibility::WorkBytes - 16, 0xffffffffu);
        if (receiver.alternateShader)
        {
            command.FillBuffer(receiver.work.GetNativeBuffer(), VansGIReceiverVisibility::WorkBytes, sizeof(glm::uvec4), 0u);
            work.clearBytes += sizeof(glm::uvec4);
        }
        command.FillBuffer(receiver.anchors.GetNativeBuffer(), 0, receiver.anchors.GetBufferSize(), 0xffffffffu);
        work.clearBytes += VansGIReceiverVisibility::WorkBytes + receiver.anchors.GetBufferSize();
        barrier(VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT,
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
        if (invalidation.Any() && params.frame.z != 0u && params.frame.w != 0u)
        {
            VANS_GPU_SCOPE_LANE(handle, "DDGI.ReceiverVisibilityInvalidate", (m_AsyncComputeEnabled ? Vans::VansGpuQueueLane::Compute : Vans::VansGpuQueueLane::Graphics));
            RecordGIReceiverInvalidation(command, receiver, m_Scene->GetGlobalDescriptorSetLayout(),
                m_Scene->GetGlobalDescriptorSet(), receiverSet, params.frame, invalidation, work);
        }
        {
            VANS_GPU_SCOPE_LANE(handle, "DDGI.ReceiverStableAnchors", (m_AsyncComputeEnabled ? Vans::VansGpuQueueLane::Compute : Vans::VansGpuQueueLane::Graphics));
            RecordGIReceiverStableAnchors(command, receiver, m_Scene->GetGlobalDescriptorSetLayout(),
                m_Scene->GetGlobalDescriptorSet(), receiverSet, params.frame, m_CameraData.viewProjectionMatrix, work);
        }
        if (m_CurrentRenderSceneSnapshot.features.usesFixedWorldGI)
        {
            if (!m_GIReceiverBiasFrameRecorded || m_GIReceiverBiasRecordingSerial != GetFrameRecordingSerial() ||
                (rayTracingContext.IsReady() && !m_GIReceiverBiasMeasured))
                throw std::logic_error("Fixed-world GI demand did not prepare its current bias");
        }
        else UpdateGIReceiverBias(command); // Clipmap preserves its existing late bias schedule.
        command.EnsureComputeShader(*receiver.prepareShader, {m_Scene->GetGlobalDescriptorSetLayout(), receiver.layout});
        command.DispatchCompute(*receiver.prepareShader, (width + 7) / 8, (height + 7) / 8, 1,
            {m_Scene->GetGlobalDescriptorSet(), receiverSet}, &params, sizeof(params));
        work.preparedAnchors += uint64_t(width) * height;
        if (receiver.alternateShader && m_CurrentRenderSceneSnapshot.features.usesFixedWorldGI && params.frame.w != 0u)
        {
            GIReceiverComputeDependency(command);
            command.EnsureComputeShader(*receiver.alternateShader, {m_Scene->GetGlobalDescriptorSetLayout(), receiver.layout});
            command.DispatchCompute(*receiver.alternateShader, (width + 7) / 8, (height + 7) / 8, 1,
                {m_Scene->GetGlobalDescriptorSet(), receiverSet}, &params, sizeof(params));
        }
    }
    barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR,
        VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    if (params.frame.w != 0u)
    {
        VANS_GPU_SCOPE_LANE(handle, "DDGI.ReceiverVisibilityTrace", (m_AsyncComputeEnabled ? Vans::VansGpuQueueLane::Compute : Vans::VansGpuQueueLane::Graphics));
        if (!rayTracingContext.DispatchReceiverVisibility(this, command, m_Scene, receiver.layout, receiverSet, work))
            throw std::runtime_error("GI receiver visibility trace pipeline is unavailable");
    }
    barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR,
        VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT);
    work.historyCopyBytes += rayTracingContext.CopyPublishedProbeStateHistory(command);
    barrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
    // 提交成功后，本次写入的接收者缓冲成为下一帧历史。
}
