#include "VansVKDevice.h"
#include "../../../../EngineAssets/Shaders/SSGI/SSGIReconstructSplitPolicy.h"

#include "VansVKDescriptorManager.h"

#include "VansRenderPass.h"

#include "../VansScene.h"
#include "../VansCamera.h"
#include "../VansTemporalProjection.h"
#include "../AtmosphereCore/VansAtmosphereSystem.h"

#include "../VansRenderBootstrapSettings.h"
#include "../../Util/VansJobSystem.h"
#include "../../Util/VansProfiler.h"
#include "../GICore/VansGIFrameCost.h"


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

		if (m_SSGI.params.GetNativeBuffer() == VK_NULL_HANDLE)
			return;

		VansSSGIParameters data = BuildSSGIParameters(
			settings, m_RenderWidth, m_RenderHeight);
        // 以实际发布的资源为准；无几何时作者配置不代表存在可采样探针。
        data.regionInfo.x = float(rayTracingContext.GetGIRegionCount());
        data.regionInfo.w = rayTracingContext.UsesSparseGI() ? 1.0f : 0.0f;
        if (!SupportsRayTracing()) data.deferredProbeDebug.x = data.directionalReconstruction.x = 0.f;
        if (m_SSGI.directional && rayTracingContext.IsReady())
        {
            for (uint32_t index = 0; index < rayTracingContext.GetGIRegionCount(); ++index)
            {
                // Bias tracing also consumes these bounds directly. Never
                // substitute removed authoring regions or a zero-size box.
                const auto& region=*rayTracingContext.GetGIRegionResolved(index);
                auto& destination=data.regions[index];
                destination.volumeMin=glm::vec4(region.volumeMin,0.f);
                destination.volumeSizeAndBias=glm::vec4(region.volumeSize,region.normalBias);
                destination.traceParams=glm::vec4(region.trace.maxDistance,VansSSGIParameters::ScreenTraceFadeStartRatio,region.volumeFadeDistance,0.f);
                destination.gridDimensionsAndPriority=glm::vec4(glm::vec3(region.gridDimensions),region.priority);
            }
        }
		m_SSGI.params.SetBufferData(&data, 0, sizeof(data));
	}

    void VansVKDevice::UpdateSSGI(VansRenderPassManager* renderPassManager, VansVKCommandBuffer& computeCmd)
    {
        VANS_CPU_SCOPE(GIProfileScope(GICostStage::ReconstructRecord));
        const uint32_t slot=GetFrameResourceSlot();
        if(m_SSGI.sets.size()<=slot)return;
        auto& ssgi=m_SSGI;
        auto* raw=m_SSGI.GetImage(VansVKSSGI::Image::Result);
        if(!raw)return;
        const auto globalLayout=m_Scene->GetGlobalDescriptorSetLayout();
        const auto globalSet=m_Scene->GetGlobalDescriptorSet();
        if(ssgi.directional && !ssgi.partitioned)
        {
            auto* current=m_SSGI.GetImage(ssgi.ProbeHistoryImage(ssgi.history.WriteIndex()));
            auto* descriptors=VansVKDescriptorManager::GetInstance();
            descriptors->BeginDescriptorUpdate();
            descriptors->WriteImageDescriptor(ssgi.sets[slot],SSGI_BINDING_PROBE_CACHE_RADIANCE,
                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,{{current->GetSampler(),current->GetImageView(),VK_IMAGE_LAYOUT_GENERAL}});
            descriptors->CommitDescriptorUpdates();
        }
        // 分区两阶段复用同一网格，mask 大小与实际 raw extent 必须一致。
        const uint32_t groupSizeX=ssgi.partitioned?VansVKSSGI::DirectionalTileSize:8u;
        const uint32_t groupSizeY=8u;
        const uint32_t pixelShiftX=ssgi.partitioned?groupSizeX/2u:0u;
        const auto extent = raw->GetImageDimension();
        const uint32_t groupsX=(extent.width+pixelShiftX+groupSizeX-1u)/groupSizeX;
        const uint32_t groupsY=(extent.height+groupSizeY-1u)/groupSizeY;
        if(ssgi.splitReconstruction && (ssgi.splitReconstructGroups!=glm::uvec2(groupsX,groupsY) ||
            !ssgi.splitFallbackMasks[slot].GetNativeBuffer()))throw std::logic_error("Split SSGI mask grid mismatch");
        if(ssgi.splitValidationEnabled)
        {
            auto* reference=m_SSGI.GetImage(VansVKSSGI::Image::SplitReferenceRaw);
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
                {{VK_NULL_HANDLE,reference->GetImageView(),VK_IMAGE_LAYOUT_GENERAL}});
            const auto& stats=ssgi.splitReferenceStats[slot];
            descriptors->WriteBufferDescriptor(target,35u,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,{{stats.GetNativeBuffer(),0,stats.GetBufferSize()}});
            descriptors->CommitDescriptorUpdates();
            VkMemoryBarrier beforeClear{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            beforeClear.srcAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
            beforeClear.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
            computeCmd.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,{beforeClear});
            VkClearColorValue sentinel{};
            for(float& value:sentinel.float32)value=std::numeric_limits<float>::quiet_NaN();
            computeCmd.ClearColorImage(*raw,VK_IMAGE_LAYOUT_GENERAL,sentinel);
            computeCmd.ClearColorImage(*reference,VK_IMAGE_LAYOUT_GENERAL,sentinel);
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
            computeCmd.DispatchCompute(*ssgi.reconstructCompareShader,(extent.width+15u)/16u,(extent.height+7u)/8u,1,
                {ssgi.reconstructCompareSets[slot]});
        }
        recorded.reconstructedPixels+=uint64_t(extent.width)*extent.height;
    }

	void VansVKDevice::UpdateSSGIProbeCache(
		VansRenderPassManager* renderPassManager,
		VansVKCommandBuffer& computeCmd)
	{
        VANS_CPU_SCOPE(GIProfileScope(GICostStage::ScreenCacheRecord));
		if (m_SSGI.probeCacheShader == nullptr ||
			m_SSGI.probeCacheSets.size() <
				2u * VansCommandRecordingConfig::MaximumFramesInFlight)
		{
			return;
		}

		auto* output = m_SSGI.GetImage(
            m_SSGI.directional?VansVKSSGI::Image::ProbeCacheRadiance:VansVKSSGI::Image::ClipmapBaseline);
		if (output == nullptr)
			return;

        const auto extent = output->GetImageDimension();
        const auto& ssgi=m_SSGI;
        const auto cacheSet=ssgi.probeCacheSets[2u*GetFrameResourceSlot()+ssgi.history.WriteIndex()];
        const uint32_t preparedSurface=rayTracingContext.HasRecordedUniformProbeSurface(GetFrameRecordingSerial())?1u:0u;
        auto& work = m_RecordedGIConsumerWork.ssgi;
        if(ssgi.nearTraceShader && rayTracingContext.DispatchScreenProbeNearTrace(*this,computeCmd,*m_Scene,
            *ssgi.nearTraceShader,ssgi.probeCacheLayout,cacheSet,extent.width,extent.height,
            preparedSurface))
        {
            work.cacheDispatch = VansSSGIProbeCacheDispatch::NearTrace;
            work.cacheTexels += uint64_t(extent.width) * extent.height;
            return;
        }
        VANS_GPU_SCOPE_LANE(computeCmd.GetVKCommandBuffer(), GIProfileScope(GICostStage::ScreenCacheCompute),
            m_AsyncComputeEnabled ? Vans::VansGpuQueueLane::Compute : Vans::VansGpuQueueLane::Graphics);
		computeCmd.EnsureComputeShader(
			*m_SSGI.probeCacheShader,
			{ m_Scene->GetGlobalDescriptorSetLayout(), m_SSGI.probeCacheLayout });
		computeCmd.DispatchCompute(
			*m_SSGI.probeCacheShader,
			m_SSGI.directional?extent.width:(extent.width + 7u) / 8u,
			m_SSGI.directional?extent.height:(extent.height + 7u) / 8u,
			1,
			{ m_Scene->GetGlobalDescriptorSet(),
				cacheSet },
            m_SSGI.partitioned?&preparedSurface:nullptr,m_SSGI.partitioned?sizeof(preparedSurface):0u);
        work.cacheDispatch = ssgi.nearTraceShader
            ? VansSSGIProbeCacheDispatch::ComputeFallback : VansSSGIProbeCacheDispatch::Compute;
        work.cacheTexels += uint64_t(extent.width) * extent.height;

	}


    void VansVKDevice::FilterClipmapSSGIDirections(VansVKCommandBuffer& command)
    {
        if(m_SSGI.directional)return;
        auto* output=m_SSGI.GetImage(VansVKSSGI::Image::ClipmapFilteredDirections);
        if(!output || !m_SSGI.clipmapFilterShader || !m_SSGI.clipmapFilterLayout)
            throw std::logic_error("Clipmap SSGI directional filter is incomplete");
        const auto extent=output->GetImageDimension();
        command.EnsureComputeShader(*m_SSGI.clipmapFilterShader,
            {m_Scene->GetGlobalDescriptorSetLayout(),m_SSGI.clipmapFilterLayout});
        command.DispatchCompute(*m_SSGI.clipmapFilterShader,(extent.width+1u)/2u,extent.height,1u,
            {m_Scene->GetGlobalDescriptorSet(),m_SSGI.clipmapFilterSets.at(2u*GetFrameResourceSlot()+m_SSGI.history.WriteIndex())});
    }

	void VansVKDevice::TemporalFilterSSGI(VansRenderPassManager* renderPassManager, VansVKCommandBuffer& computeCmd)

	{


		uint32_t writeIdx = m_SSGI.history.WriteIndex();





		computeCmd.EnsureComputeShader(*m_SSGI.temporalShader, { m_Scene->GetGlobalDescriptorSetLayout(), m_SSGI.temporalLayout });

		computeCmd.DispatchCompute(*m_SSGI.temporalShader, (m_RenderWidth + 7) / 8, (m_RenderHeight + 7) / 8, 1,
			{ m_Scene->GetGlobalDescriptorSet(), m_SSGI.temporalSets[2u * GetFrameResourceSlot() + writeIdx] });
        m_RecordedGIConsumerWork.ssgi.temporalPixels += uint64_t(m_RenderWidth) * m_RenderHeight;

	}










    void VansVKDevice::UpdateGIReceiverDescriptorSet()
    {
        auto* passes = VansRenderPassManager::GetInstance();
        const auto selection = GetCurrentFrameResourceSelection();
        const uint32_t slot = selection.frameSlot, target = selection.gbufferTargetSlot;
        if (!passes || slot >= m_GIReceiverDescSetGeneration.size() ||
            target >= passes->GetGBufferFrameTargetCount())
            throw std::logic_error("GI receiver descriptor frame selection is unavailable");
        const auto& receiver = m_GIReceiverVisibility;
        const auto& visibility = receiver.WriteBuffer();
        const VkBuffer writeBuffer = visibility.GetNativeBuffer();
        if (IsFeatureDescriptorCurrent(m_GIReceiverDescSetGeneration[slot]) &&
            m_GIReceiverGBufferTargetSlot[slot] == target && m_GIReceiverWriteBuffer[slot] == writeBuffer) return;
        const auto gi = rayTracingContext.BuildGIConsumerDescriptors();
        auto* historyA = m_SSGI.GetImage(VansVKSSGI::Image::SurfaceHistoryA);
        auto* historyB = m_SSGI.GetImage(VansVKSSGI::Image::SurfaceHistoryB);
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
            {{historyA->GetSampler(), historyA->GetImageView(), VK_IMAGE_LAYOUT_GENERAL},
             {historyB->GetSampler(), historyB->GetImageView(), VK_IMAGE_LAYOUT_GENERAL}});
        descriptors->WriteBufferDescriptor(set, 4u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
            {{m_SSGI.params.GetNativeBuffer(), 0, m_SSGI.params.GetBufferSize()}});
        descriptors->WriteBufferDescriptor(set, 6u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, gi->layout);
        descriptors->WriteBufferDescriptor(set, 7u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, gi->probeState);
        descriptors->WriteBufferDescriptor(set, 8u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, gi->previousProbeState);
        const auto bindBuffer = [&](uint32_t binding, const VansVKBuffer& buffer)
        {
            descriptors->WriteBufferDescriptor(set, binding, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                {{buffer.GetNativeBuffer(), 0, buffer.GetBufferSize()}});
        };
        bindBuffer(9u, receiver.PublishedBuffer()); bindBuffer(10u, visibility);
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
		const auto& sky = m_Scene->GetSkyLighting();
		auto* diffuseIrradiance = sky.DiffuseIrradiance();
		if (diffuseIrradiance == nullptr)
			return;
		auto& receiver = m_GIReceiverVisibility;
		const auto& receiverVisibility = receiver.WriteBuffer();
		const VkBuffer receiverWriteBuffer = receiverVisibility.GetNativeBuffer();
		// Only the retired frame slot may be rewritten. A target change refreshes
		// every SSGI reader in this slot before it records GPU commands.
		if (IsFeatureDescriptorCurrent(m_GIDataDescSetGeneration[frameSlot]) &&
			m_GIDataGBufferTargetSlot[frameSlot] == gbufferTargetSlot &&
			m_GIDataReceiverWriteBuffer[frameSlot] == receiverWriteBuffer)
			return;
		const bool resetReceiverHistory = std::none_of(
			m_GIDataDescSetGeneration.begin(), m_GIDataDescSetGeneration.end(),
			[this](uint64_t generation) { return IsFeatureDescriptorCurrent(generation); });

		VansVKImage& skyDiffuse = diffuseIrradiance->GetImage();
        auto& ssgiSky=m_SSGI.directional?sky.Radiance()->GetImage():skyDiffuse;




		VansVKImage* ssgiResult = m_SSGI.GetImage(VansVKSSGI::Image::Result);

		const auto giDescriptors = rayTracingContext.BuildGIConsumerDescriptors();
		auto* hzbResult = GetSceneDepthPyramid();

		VansVKImage* ssgiTemporalA = m_SSGI.GetImage(VansVKSSGI::Image::TemporalA);

		VansVKImage* ssgiTemporalB = m_SSGI.GetImage(VansVKSSGI::Image::TemporalB);



		VansVKImage* ssgiSurfaceHistoryA = m_SSGI.GetImage(VansVKSSGI::Image::SurfaceHistoryA);

		VansVKImage* ssgiSurfaceHistoryB = m_SSGI.GetImage(VansVKSSGI::Image::SurfaceHistoryB);

		VansVKImage* ssgiFilterResult = m_SSGI.RecordedLightingImage();
		VansVKImage* ssgiProbeCacheRadiance = m_SSGI.GetImage(
            m_SSGI.partitioned?VansVKSSGI::Image::PartitionRadiance:
                m_SSGI.directional?VansVKSSGI::Image::ProbeCacheRadiance:VansVKSSGI::Image::ClipmapBaseline);
		VansVKImage* ssgiProbeCacheSurface = m_SSGI.GetImage(
			VansVKSSGI::Image::ProbeCacheSurface);



		if (m_SSGI.probeCacheSets.size() < 2u * VansCommandRecordingConfig::MaximumFramesInFlight ||
			m_SSGI.temporalSets.size() < 2u * VansCommandRecordingConfig::MaximumFramesInFlight ||
			m_SSGI.sets.size() != VansCommandRecordingConfig::MaximumFramesInFlight ||
            (receiver.enabled && receiver.sets.size() != VansCommandRecordingConfig::MaximumFramesInFlight) ||
            ssgiResult == nullptr || !giDescriptors || hzbResult == nullptr || ssgiTemporalA == nullptr || ssgiTemporalB == nullptr ||

			ssgiFilterResult == nullptr ||
			ssgiProbeCacheRadiance == nullptr || ssgiProbeCacheSurface == nullptr ||
			ssgiSurfaceHistoryA == nullptr || ssgiSurfaceHistoryB == nullptr)

		{

			return;

		}
		const VkDescriptorSet ssgiSet = m_SSGI.sets[frameSlot];



		VansVKDescriptorManager::GetInstance()->BeginDescriptorUpdate();

		VansVKDescriptorManager::GetInstance()->WriteBufferDescriptor(ssgiSet, PassBinding::CBUFFER_6, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, {

					{

						m_SSGI.params.GetNativeBuffer(),

						0,

						m_SSGI.params.GetBufferSize()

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

        if(m_SSGI.directional)
            VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(ssgiSet,PassBinding::TEXTURE_1,
                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,{{depth.GetSampler(),depth.GetImageView(),VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL}});

        if(!m_SSGI.directional)
        {
            auto* filtered=m_SSGI.GetImage(VansVKSSGI::Image::ClipmapFilteredDirections);
            VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(ssgiSet,PassBinding::TEXTURE_2,
                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,{{filtered->GetSampler(),filtered->GetImageView(),VK_IMAGE_LAYOUT_GENERAL}});
        }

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

						ssgiResult->GetSampler(),

						ssgiResult->GetImageView(),

						VK_IMAGE_LAYOUT_GENERAL

					}

				}, 0);



        if(m_SSGI.directional)
            VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(ssgiSet,PassBinding::TEXTURE_10,
                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,{{hzbResult->GetSampler(),hzbResult->GetImageView(),VK_IMAGE_LAYOUT_GENERAL}});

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
			{{ ssgiProbeCacheRadiance->GetSampler(), ssgiProbeCacheRadiance->GetImageView(), VK_IMAGE_LAYOUT_GENERAL }},
			0);
		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(
			ssgiSet,
			SSGI_BINDING_PROBE_CACHE_SURFACE,
			VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
			{{ ssgiProbeCacheSurface->GetSampler(), ssgiProbeCacheSurface->GetImageView(), VK_IMAGE_LAYOUT_GENERAL }},
			0);

        VansVKDescriptorManager::GetInstance()->WriteBufferDescriptor(ssgiSet, 28u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
            {{m_SSGI.temporalParams[frameSlot].GetNativeBuffer(), 0, m_SSGI.temporalParams[frameSlot].GetBufferSize()}});
        auto* descriptorManager = VansVKDescriptorManager::GetInstance();
        if(m_SSGI.directional)
        {
            const auto& stats=m_SSGI.directionalStats[frameSlot];
            if(m_SSGI.partitioned)
                descriptorManager->WriteImageDescriptor(ssgiSet,40u,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                    {{ssgiSurfaceHistoryA->GetSampler(),ssgiSurfaceHistoryA->GetImageView(),VK_IMAGE_LAYOUT_GENERAL},
                     {ssgiSurfaceHistoryB->GetSampler(),ssgiSurfaceHistoryB->GetImageView(),VK_IMAGE_LAYOUT_GENERAL}});
            if(m_SSGI.partitioned)for(uint32_t i=0;i<2;++i)
            {
                auto* texture=m_SSGI.GetImage(i==0?VansVKSSGI::Image::PartitionRadiance:VansVKSSGI::Image::PartitionLeaves);
                descriptorManager->WriteImageDescriptor(ssgiSet,37u+i,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                    {{i==0?texture->GetSampler():m_SSGI.directionalIdentitySampler,
                        texture->GetImageView(),VK_IMAGE_LAYOUT_GENERAL}});
                for(uint32_t write=0;write<2;++write)
                    descriptorManager->WriteImageDescriptor(m_SSGI.probeCacheSets[2u*frameSlot+write],37u+i,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                        {{texture->GetSampler(),texture->GetImageView(),VK_IMAGE_LAYOUT_GENERAL}});
            }
            const VkDescriptorBufferInfo statsInfo{stats.GetNativeBuffer(),0,stats.GetBufferSize()};
            for(VkDescriptorSet set:{ssgiSet,m_SSGI.probeCacheSets[2u*frameSlot],m_SSGI.probeCacheSets[2u*frameSlot+1u]})
            {
                descriptorManager->WriteImageDescriptor(set,31u,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,giDescriptors->radiance);
                descriptorManager->WriteBufferDescriptor(set,35u,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,{statsInfo});
                descriptorManager->WriteBufferDescriptor(set,36u,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,giDescriptors->scheduleControls);
            }
        }
        const VkDescriptorBufferInfo receiverInfo{receiverWriteBuffer, 0, receiverVisibility.GetBufferSize()};
        descriptorManager->WriteBufferDescriptor(ssgiSet, 26u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, {receiverInfo});
        for (uint32_t historyWrite = 0u; historyWrite < 2u; ++historyWrite)
            descriptorManager->WriteBufferDescriptor(
                m_SSGI.probeCacheSets[2u * frameSlot + historyWrite],
                24u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, {receiverInfo});
        const VkDescriptorBufferInfo biasInfo{receiver.bias.GetNativeBuffer(), 0, receiver.bias.GetBufferSize()};
        descriptorManager->WriteBufferDescriptor(ssgiSet, 27u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, {biasInfo});
        for (uint32_t historyWrite = 0u; historyWrite < 2u; ++historyWrite)
            descriptorManager->WriteBufferDescriptor(
                m_SSGI.probeCacheSets[2u * frameSlot + historyWrite],
                30u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, {biasInfo});
        if (resetReceiverHistory)
            receiver.state.frame = 0; // Only a resource generation change resets GI history.

        VansVKDescriptorManager::GetInstance()->WriteBufferDescriptor(ssgiSet,
            25u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, giDescriptors->layout);
		auto& motionVector = renderPassManager->GetMotionVector(gbufferTargetSlot);
		for (uint32_t setIndex = 2u * frameSlot; setIndex < 2u * (frameSlot + 1u); ++setIndex)
        {
			const uint32_t historyWrite = setIndex % 2u;
			const VkDescriptorSet probeCacheSet = m_SSGI.probeCacheSets[setIndex];
            auto* cacheOutput=m_SSGI.GetImage(m_SSGI.ProbeHistoryImage(historyWrite));
            if(m_SSGI.directional)
            {
                auto* identity=m_SSGI.GetImage(VansVKSSGI::IdentityImage(historyWrite));
                auto* previousIdentity=m_SSGI.GetImage(VansVKSSGI::IdentityImage(historyWrite^1u));
                auto* previous=m_SSGI.GetImage(m_SSGI.ProbeHistoryImage(historyWrite^1u));
                descriptorManager->WriteImageDescriptor(probeCacheSet,32u,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                    {{identity->GetSampler(),identity->GetImageView(),VK_IMAGE_LAYOUT_GENERAL}});
                descriptorManager->WriteImageDescriptor(probeCacheSet,33u,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                    {{m_SSGI.directionalIdentitySampler,previousIdentity->GetImageView(),VK_IMAGE_LAYOUT_GENERAL}});
                descriptorManager->WriteImageDescriptor(probeCacheSet,34u,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                    {{previous->GetSampler(),previous->GetImageView(),VK_IMAGE_LAYOUT_GENERAL}});
            }
            else
            {
                auto* directions=m_SSGI.GetImage(VansVKSSGI::ClipmapDirectionImage(historyWrite));
                auto* previousDirections=m_SSGI.GetImage(VansVKSSGI::ClipmapDirectionImage(historyWrite^1u));
                descriptorManager->WriteImageDescriptor(probeCacheSet,SSGI_PROBE_CACHE_BINDING_DIRECTIONS_OUTPUT,
                    VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,{{directions->GetSampler(),directions->GetImageView(),VK_IMAGE_LAYOUT_GENERAL}});
                descriptorManager->WriteImageDescriptor(probeCacheSet,SSGI_PROBE_CACHE_BINDING_DIRECTIONS_HISTORY,
                    VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,{{previousDirections->GetSampler(),previousDirections->GetImageView(),VK_IMAGE_LAYOUT_GENERAL}});
                const auto filterSet=m_SSGI.clipmapFilterSets.at(2u*frameSlot+historyWrite);
                const auto& statistics=m_SSGI.clipmapStats[frameSlot];
                descriptorManager->WriteBufferDescriptor(probeCacheSet,SSGI_CLIPMAP_STATISTICS_BINDING,
                    VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,{{statistics.GetNativeBuffer(),0,statistics.GetBufferSize()}});
                VansVKImage* sources[]={directions,ssgiProbeCacheRadiance,ssgiProbeCacheSurface,
                    &positionGbuffer,&normal,&materialGbuffer};
                for(uint32_t binding=0;binding<6u;++binding)
                {
                    auto* source=sources[binding];
                    descriptorManager->WriteImageDescriptor(filterSet,binding,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                        {{source->GetSampler(),source->GetImageView(),binding<3u?VK_IMAGE_LAYOUT_GENERAL:VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}});
                }
                auto* filtered=m_SSGI.GetImage(VansVKSSGI::Image::ClipmapFilteredDirections);
                descriptorManager->WriteImageDescriptor(filterSet,6u,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                    {{filtered->GetSampler(),filtered->GetImageView(),VK_IMAGE_LAYOUT_GENERAL}});
                descriptorManager->WriteBufferDescriptor(filterSet,7u,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                    {{m_SSGI.params.GetNativeBuffer(),0,m_SSGI.params.GetBufferSize()}});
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
                {{ cacheOutput->GetSampler(), cacheOutput->GetImageView(), VK_IMAGE_LAYOUT_GENERAL }}, 0);
            VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(
                probeCacheSet, SSGI_PROBE_CACHE_BINDING_OUTPUT_SURFACE,
                VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                {{ ssgiProbeCacheSurface->GetSampler(), ssgiProbeCacheSurface->GetImageView(), VK_IMAGE_LAYOUT_GENERAL }}, 0);
            VansVKDescriptorManager::GetInstance()->WriteBufferDescriptor(
                probeCacheSet, SSGI_PROBE_CACHE_BINDING_INFO_UBO,
                VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                {{ m_SSGI.params.GetNativeBuffer(), 0, m_SSGI.params.GetBufferSize() }}, 0);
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
                20u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, giDescriptors->layout);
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
                {{ hzbResult->GetSampler(), hzbResult->GetImageView(), VK_IMAGE_LAYOUT_GENERAL }},
                0);

            VansVKImage* historySurface = historyWrite == 0u ? ssgiSurfaceHistoryB : ssgiSurfaceHistoryA;
            VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(probeCacheSet, SSGI_PROBE_CACHE_BINDING_HISTORY_SURFACE,
                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, {{historySurface->GetSampler(), historySurface->GetImageView(), VK_IMAGE_LAYOUT_GENERAL}});
            VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(probeCacheSet, SSGI_PROBE_CACHE_BINDING_MOTION_VECTOR,
                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, {{motionVector.GetSampler(), motionVector.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}});
            VansVKDescriptorManager::GetInstance()->WriteBufferDescriptor(probeCacheSet, SSGI_PROBE_CACHE_BINDING_HISTORY_INFO,
				VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, {{m_SSGI.temporalParams[frameSlot].GetNativeBuffer(), 0,
					m_SSGI.temporalParams[frameSlot].GetBufferSize()}});
        }

		VansVKDescriptorManager::GetInstance()->CommitDescriptorUpdates();





		VansVKDescriptorManager::GetInstance()->BeginDescriptorUpdate();
		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(m_SSGI.temporalSets[2u * frameSlot], SSGITemporalPassBinding::SSGI_TEMPORAL_BINDING_POSITION, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, { { positionGbuffer.GetSampler(), positionGbuffer.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } }, 0);

		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(m_SSGI.temporalSets[2u * frameSlot], SSGITemporalPassBinding::SSGI_TEMPORAL_BINDING_MOTION_VECTOR, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, { { motionVector.GetSampler(), motionVector.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } }, 0);

		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(m_SSGI.temporalSets[2u * frameSlot], SSGITemporalPassBinding::SSGI_TEMPORAL_BINDING_HISTORY_GI, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, { { ssgiTemporalB->GetSampler(), ssgiTemporalB->GetImageView(), VK_IMAGE_LAYOUT_GENERAL } }, 0);

		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(m_SSGI.temporalSets[2u * frameSlot], SSGITemporalPassBinding::SSGI_TEMPORAL_BINDING_CURRENT_GI, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, { { ssgiResult->GetSampler(), ssgiResult->GetImageView(), VK_IMAGE_LAYOUT_GENERAL } }, 0);

		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(m_SSGI.temporalSets[2u * frameSlot], SSGITemporalPassBinding::SSGI_TEMPORAL_BINDING_ACCUMULATED_GI, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, { { ssgiTemporalA->GetSampler(), ssgiTemporalA->GetImageView(), VK_IMAGE_LAYOUT_GENERAL } }, 0);

		VansVKDescriptorManager::GetInstance()->WriteBufferDescriptor(m_SSGI.temporalSets[2u * frameSlot], SSGITemporalPassBinding::SSGI_TEMPORAL_BINDING_INFO_UBO, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, { { m_SSGI.temporalParams[frameSlot].GetNativeBuffer(), 0, m_SSGI.temporalParams[frameSlot].GetBufferSize() } }, 0);
		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(m_SSGI.temporalSets[2u * frameSlot], SSGITemporalPassBinding::SSGI_TEMPORAL_BINDING_HISTORY_SURFACE, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, { { ssgiSurfaceHistoryB->GetSampler(), ssgiSurfaceHistoryB->GetImageView(), VK_IMAGE_LAYOUT_GENERAL } }, 0);
		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(m_SSGI.temporalSets[2u * frameSlot], SSGITemporalPassBinding::SSGI_TEMPORAL_BINDING_CURRENT_NORMAL, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, { { normal.GetSampler(), normal.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } }, 0);
		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(m_SSGI.temporalSets[2u * frameSlot], SSGITemporalPassBinding::SSGI_TEMPORAL_BINDING_CURRENT_MATERIAL, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, { { materialGbuffer.GetSampler(), materialGbuffer.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } }, 0);
		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(m_SSGI.temporalSets[2u * frameSlot], SSGITemporalPassBinding::SSGI_TEMPORAL_BINDING_OUTPUT_SURFACE, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, { { ssgiSurfaceHistoryA->GetSampler(), ssgiSurfaceHistoryA->GetImageView(), VK_IMAGE_LAYOUT_GENERAL } }, 0);

		VansVKDescriptorManager::GetInstance()->CommitDescriptorUpdates();



		VansVKDescriptorManager::GetInstance()->BeginDescriptorUpdate();

		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(m_SSGI.temporalSets[2u * frameSlot + 1u], SSGITemporalPassBinding::SSGI_TEMPORAL_BINDING_POSITION, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, { { positionGbuffer.GetSampler(), positionGbuffer.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } }, 0);

		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(m_SSGI.temporalSets[2u * frameSlot + 1u], SSGITemporalPassBinding::SSGI_TEMPORAL_BINDING_MOTION_VECTOR, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, { { motionVector.GetSampler(), motionVector.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } }, 0);

		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(m_SSGI.temporalSets[2u * frameSlot + 1u], SSGITemporalPassBinding::SSGI_TEMPORAL_BINDING_HISTORY_GI, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, { { ssgiTemporalA->GetSampler(), ssgiTemporalA->GetImageView(), VK_IMAGE_LAYOUT_GENERAL } }, 0);

		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(m_SSGI.temporalSets[2u * frameSlot + 1u], SSGITemporalPassBinding::SSGI_TEMPORAL_BINDING_CURRENT_GI, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, { { ssgiResult->GetSampler(), ssgiResult->GetImageView(), VK_IMAGE_LAYOUT_GENERAL } }, 0);

		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(m_SSGI.temporalSets[2u * frameSlot + 1u], SSGITemporalPassBinding::SSGI_TEMPORAL_BINDING_ACCUMULATED_GI, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, { { ssgiTemporalB->GetSampler(), ssgiTemporalB->GetImageView(), VK_IMAGE_LAYOUT_GENERAL } }, 0);

		VansVKDescriptorManager::GetInstance()->WriteBufferDescriptor(m_SSGI.temporalSets[2u * frameSlot + 1u], SSGITemporalPassBinding::SSGI_TEMPORAL_BINDING_INFO_UBO, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, { { m_SSGI.temporalParams[frameSlot].GetNativeBuffer(), 0, m_SSGI.temporalParams[frameSlot].GetBufferSize() } }, 0);
		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(m_SSGI.temporalSets[2u * frameSlot + 1u], SSGITemporalPassBinding::SSGI_TEMPORAL_BINDING_HISTORY_SURFACE, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, { { ssgiSurfaceHistoryA->GetSampler(), ssgiSurfaceHistoryA->GetImageView(), VK_IMAGE_LAYOUT_GENERAL } }, 0);
		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(m_SSGI.temporalSets[2u * frameSlot + 1u], SSGITemporalPassBinding::SSGI_TEMPORAL_BINDING_CURRENT_NORMAL, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, { { normal.GetSampler(), normal.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } }, 0);
		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(m_SSGI.temporalSets[2u * frameSlot + 1u], SSGITemporalPassBinding::SSGI_TEMPORAL_BINDING_CURRENT_MATERIAL, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, { { materialGbuffer.GetSampler(), materialGbuffer.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } }, 0);
		VansVKDescriptorManager::GetInstance()->WriteImageDescriptor(m_SSGI.temporalSets[2u * frameSlot + 1u], SSGITemporalPassBinding::SSGI_TEMPORAL_BINDING_OUTPUT_SURFACE, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, { { ssgiSurfaceHistoryB->GetSampler(), ssgiSurfaceHistoryB->GetImageView(), VK_IMAGE_LAYOUT_GENERAL } }, 0);

		VansVKDescriptorManager::GetInstance()->CommitDescriptorUpdates();



		MarkFeatureDescriptorCurrent(m_GIDataDescSetGeneration[frameSlot]);
		m_GIDataGBufferTargetSlot[frameSlot] = gbufferTargetSlot;
		m_GIDataReceiverWriteBuffer[frameSlot] = receiverWriteBuffer;

	}




	void VansVKDevice::AtrousFilterSSGI(VansRenderPassManager* renderPassManager, VansVKCommandBuffer& computeCmd)
	{
		if (m_SSGI.atrousShader == nullptr ||
			m_SSGI.atrousSets.size() !=
				2u * VansCommandRecordingConfig::MaximumFramesInFlight)
			return;
		const uint32_t frameSlot = GetFrameResourceSlot();
		const uint32_t descriptorBase = 2u * frameSlot;

		const uint32_t temporalWrite = m_SSGI.history.WriteIndex();
		VansVKImage* temporalResult = m_SSGI.GetImage(
			temporalWrite == 0u ? VansVKSSGI::Image::TemporalA : VansVKSSGI::Image::TemporalB);
		VansVKImage* atrousIntermediate = m_SSGI.GetImage(VansVKSSGI::Image::AtrousA);
		VansVKImage* filteredResult = m_SSGI.GetImage(VansVKSSGI::Image::FilterResult);
		if (temporalResult == nullptr || atrousIntermediate == nullptr || filteredResult == nullptr)
			return;

		const uint32_t gbufferTargetSlot = GetCurrentGBufferTargetSlot();
		auto& normal = renderPassManager->GetNormal(gbufferTargetSlot);
		auto& position = renderPassManager->GetGbuffer2(gbufferTargetSlot);
		auto& material = renderPassManager->GetGbuffer1(gbufferTargetSlot);
		auto* descriptorManager = VansVKDescriptorManager::GetInstance();
		auto bindPass = [&](VkDescriptorSet set, VansVKImage* input, VansVKImage* output)
		{
			descriptorManager->WriteImageDescriptor(set, SSGI_ATROUS_BINDING_INPUT_GI,
				VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, {{ input->GetSampler(), input->GetImageView(), VK_IMAGE_LAYOUT_GENERAL }});
			descriptorManager->WriteImageDescriptor(set, SSGI_ATROUS_BINDING_NORMAL,
				VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, {{ normal.GetSampler(), normal.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }});
			descriptorManager->WriteImageDescriptor(set, SSGI_ATROUS_BINDING_POSITION,
				VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, {{ position.GetSampler(), position.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }});
			descriptorManager->WriteImageDescriptor(set, SSGI_ATROUS_BINDING_MATERIAL,
				VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, {{ material.GetSampler(), material.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }});
			descriptorManager->WriteImageDescriptor(set, SSGI_ATROUS_BINDING_OUTPUT_GI,
				VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, {{ output->GetSampler(), output->GetImageView(), VK_IMAGE_LAYOUT_GENERAL }});
		};

		descriptorManager->BeginDescriptorUpdate();
		bindPass(m_SSGI.atrousSets[descriptorBase], temporalResult, atrousIntermediate);
		bindPass(m_SSGI.atrousSets[descriptorBase + 1u], atrousIntermediate, filteredResult);
		auto* coverageShader = m_SSGI.filteredCoverageShader;
		if (coverageShader)
		{
			const auto& stats = m_SSGI.directionalStats[frameSlot];
			descriptorManager->WriteBufferDescriptor(m_SSGI.atrousSets[descriptorBase + 1u],
				SSGI_ATROUS_BINDING_FILTERED_COVERAGE, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
				{{ stats.GetNativeBuffer(), 0, stats.GetBufferSize() }});
		}
		descriptorManager->CommitDescriptorUpdates();

		computeCmd.EnsureComputeShader(*m_SSGI.atrousShader,
			{ m_Scene->GetGlobalDescriptorSetLayout(), m_SSGI.atrousLayout });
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
			computeCmd.DispatchCompute(*m_SSGI.atrousShader, (m_RenderWidth + 7u) / 8u,
				(m_RenderHeight + 7u) / 8u, 1u,
				{ m_Scene->GetGlobalDescriptorSet(), m_SSGI.atrousSets[descriptorBase + iteration] },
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
            VANS_GPU_SCOPE_LANE(commandBuffer, GIProfileScope(GICostStage::ScreenCoverage), queueLane);
			RecordShaderWriteToReadMemoryDependency(computeCmd,
				VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
			computeCmd.EnsureComputeShader(*coverageShader,
				{ m_Scene->GetGlobalDescriptorSetLayout(), m_SSGI.atrousLayout });
			computeCmd.DispatchCompute(*coverageShader, (m_RenderWidth + 15u) / 16u,
				(m_RenderHeight + 15u) / 16u, 1u,
				{ m_Scene->GetGlobalDescriptorSet(), m_SSGI.atrousSets[descriptorBase + 1u] });
		}
	}



	void VansVKDevice::UpdatePunctualShadowDebugPreview(
		VansRenderPassManager& passes, VansVKCommandBuffer& commands)
	{
		if (m_PunctualShadowFrameState.ConsumeDebugPreviewRefreshRequest() &&
			m_PunctualShadowPreview.Record(commands, GetFrameResourceSlot(), passes))
			CurrentFrameContext().punctualShadowDebugPreviewWritten = true;
	}

	void VansVKDevice::UpdateAmbientSkyCache(VansVKCommandBuffer& computeCmd)
	{
        auto* camera = m_Scene->GetCamera();
        m_AmbientSkyCache.RecordUpdate(computeCmd,
            {m_Scene->GetGISettings().ambientSkyCache, rayTracingContext.GetGIWorld(),
                m_Scene->GetGlobalDescriptorSetLayout(), m_Scene->GetGlobalDescriptorSet(),
                camera ? glm::vec3(camera->GetPosition()) : glm::vec3(0.0f),
                GetFrameResourceSlot(), GetAmbientSkyCacheDebugMode(), m_AsyncComputeEnabled,
                !m_SSGI.history.HasHistory()},
            m_RecordedGIConsumerWork.ambientSky);
	}

	void VansVKDevice::UpdateGIData(VansRenderPassManager* renderPassManager, VansVKCommandBuffer& computeCmd)
	{
        VANS_CPU_SCOPE(GIProfileScope(GICostStage::ConsumerRecord));
		UpdateGIDataDescriptorSets(renderPassManager);
		const uint32_t frameSlot = GetFrameResourceSlot();
		if (frameSlot >= m_GIDataDescSetGeneration.size() ||
			!IsFeatureDescriptorCurrent(m_GIDataDescSetGeneration[frameSlot]) ||
			m_GIDataGBufferTargetSlot[frameSlot] != GetCurrentGBufferTargetSlot())
			return;
		if (m_GIDataReceiverWriteBuffer[frameSlot] != m_GIReceiverVisibility.WriteBuffer().GetNativeBuffer())
			throw std::logic_error("GI consumer descriptors have a stale receiver visibility buffer");

		if (m_SSGI.shader == nullptr ||
			m_SSGI.probeCacheShader == nullptr ||
			m_SSGI.temporalShader == nullptr ||
            (m_SSGI.directional?m_SSGI.atrousShader:m_SSGI.clipmapFilterShader) == nullptr)
		{
			return;
		}

        // Cache trace 和 Temporal 必须读取同一帧历史与 jitter；在两者之前统一上传。
        const glm::vec2 jitterDelta = m_TemporalReprojectionJitterUV;
        const auto temporalData = m_SSGI.history.PrepareFrame(m_RenderWidth,m_RenderHeight,jitterDelta,
            rayTracingContext.GetAcceptedProbeLightingSlot());
        {
            VANS_GPU_SCOPE_LANE(computeCmd.GetVKCommandBuffer(),GIProfileScope(GICostStage::ScreenHistory),
                m_AsyncComputeEnabled?Vans::VansGpuQueueLane::Compute:Vans::VansGpuQueueLane::Graphics);
        m_SSGI.RecordLightingHistory(computeCmd,frameSlot,temporalData,rayTracingContext.GetProbeLightingFeedback());
        }
        // Start only the selected reconstruction, after GI resources are ready. Its inputs
        // are independent of receiver visibility and the probe cache until dispatch.
        VansPipelineBuild reconstruct;
        if (CurrentFrameContext().frameNumber == 1 && Vans::VansJobSystem::Get().IsRunning())
            m_SSGI.shader->GetComputePipeline(GetLogicDevice(),
                { m_Scene->GetGlobalDescriptorSetLayout(), m_SSGI.layout }, &reconstruct);

        m_SSGI.BeginSamplingStats(frameSlot,GetFrameRecordingSerial());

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

        if(!m_SSGI.directional)
        {
            VANS_GPU_SCOPE_LANE(commandBuffer,GIProfileScope(GICostStage::ScreenDirectionFilter),queueLane);
            FilterClipmapSSGIDirections(computeCmd);
            RecordShaderWriteToReadMemoryDependency(computeCmd,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
        }

		{
			VANS_GPU_SCOPE_LANE(commandBuffer, GIProfileScope(GICostStage::ScreenReconstruct), queueLane);
			reconstruct.Publish();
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

        if(m_SSGI.directional)AtrousFilterSSGI(renderPassManager, computeCmd);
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
    const auto& receiver = m_GIReceiverVisibility;
    const VkBuffer biasBuffer = receiver.bias.GetNativeBuffer();
    if (biasBuffer == VK_NULL_HANDLE) return;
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
        command.FillBuffer(biasBuffer, 0, 16, 0u);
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
    VANS_GPU_SCOPE_LANE(command.GetVKCommandBuffer(), GIProfileScope(GICostStage::ReceiverBias),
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
        VANS_CPU_SCOPE(GIProfileScope(GICostStage::ReceiverRecord));
    auto& receiver = m_GIReceiverVisibility;
    const uint32_t slot = GetFrameResourceSlot();
    if (!receiver.enabled || !receiver.prepareShader || receiver.sets.size() <= slot) return;
    UpdateGIReceiverDescriptorSet();
    const VkDescriptorSet receiverSet = receiver.sets[slot];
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
    const Params params{glm::uvec4(width, height, receiver.state.frame, rayTracingContext.IsReady()),
        // Only demote stable-surface misses when geometry is unchanged. A changed
        // occluder retains the original urgent scheduling without invalidating SSGI.
        glm::vec4(jitterDelta, m_SSGI.history.HasHistory() && !invalidation.Any() ? 1.0f : 0.0f,
            float(m_SSGI.history.WriteIndex() ^ 1u))};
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
        VANS_GPU_SCOPE_LANE(handle, GIProfileScope(GICostStage::ReceiverPrepare), (m_AsyncComputeEnabled ? Vans::VansGpuQueueLane::Compute : Vans::VansGpuQueueLane::Graphics));
        {
            VANS_GPU_SCOPE_LANE(handle, GIProfileScope(GICostStage::ReceiverClear),
                m_AsyncComputeEnabled ? Vans::VansGpuQueueLane::Compute : Vans::VansGpuQueueLane::Graphics);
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
        }
        if (invalidation.Any() && params.frame.z != 0u && params.frame.w != 0u)
        {
            VANS_GPU_SCOPE_LANE(handle, GIProfileScope(GICostStage::ReceiverInvalidate), (m_AsyncComputeEnabled ? Vans::VansGpuQueueLane::Compute : Vans::VansGpuQueueLane::Graphics));
            RecordGIReceiverInvalidation(command, receiver, m_Scene->GetGlobalDescriptorSetLayout(),
                m_Scene->GetGlobalDescriptorSet(), receiverSet, params.frame, invalidation, work);
        }
        {
            VANS_GPU_SCOPE_LANE(handle, GIProfileScope(GICostStage::ReceiverStable), (m_AsyncComputeEnabled ? Vans::VansGpuQueueLane::Compute : Vans::VansGpuQueueLane::Graphics));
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
        {
            VANS_GPU_SCOPE_LANE(handle, GIProfileScope(GICostStage::ReceiverCandidates),
                m_AsyncComputeEnabled ? Vans::VansGpuQueueLane::Compute : Vans::VansGpuQueueLane::Graphics);
            command.EnsureComputeShader(*receiver.prepareShader, {m_Scene->GetGlobalDescriptorSetLayout(), receiver.layout});
            command.DispatchCompute(*receiver.prepareShader, (width + 7) / 8, (height + 7) / 8, 1,
                {m_Scene->GetGlobalDescriptorSet(), receiverSet}, &params, sizeof(params));
            work.preparedAnchors += uint64_t(width) * height;
        }
        if (receiver.alternateShader && m_CurrentRenderSceneSnapshot.features.usesFixedWorldGI && params.frame.w != 0u)
        {
            VANS_GPU_SCOPE_LANE(handle, GIProfileScope(GICostStage::ReceiverAlternate),
                m_AsyncComputeEnabled ? Vans::VansGpuQueueLane::Compute : Vans::VansGpuQueueLane::Graphics);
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
        VANS_GPU_SCOPE_LANE(handle, GIProfileScope(GICostStage::ReceiverTrace), (m_AsyncComputeEnabled ? Vans::VansGpuQueueLane::Compute : Vans::VansGpuQueueLane::Graphics));
        if (!rayTracingContext.DispatchReceiverVisibility(this, command, m_Scene, receiver.layout, receiverSet, work))
            throw std::runtime_error("GI receiver visibility trace pipeline is unavailable");
    }
    barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR,
        VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT);
    {
        VANS_GPU_SCOPE_LANE(handle, GIProfileScope(GICostStage::ReceiverHistory),
            m_AsyncComputeEnabled ? Vans::VansGpuQueueLane::Compute : Vans::VansGpuQueueLane::Graphics);
        work.historyCopyBytes += rayTracingContext.CopyPublishedProbeStateHistory(command);
    }
    barrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
    // 提交成功后，本次写入的接收者缓冲成为下一帧历史。
}
