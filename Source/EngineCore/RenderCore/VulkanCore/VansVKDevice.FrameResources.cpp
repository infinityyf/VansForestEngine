#include "VansVKDevice.h"
#include "VansFramePassSelection.h"
#include "VansRenderPass.h"
#include "../VansScene.h"
#include "../AtmosphereCore/VansNearMediaSystem.h"
#include "../CloudCore/VansVolumetricCloudSystem.h"
#include "../WaterCore/VansWaterSystem.h"
#include <utility>

namespace VansGraphics
{
	using Detail::IsFramePassEnabled;
	using Detail::IsIsolatedDeferredDebugOutput;

	void VansVKDevice::AppendSSGIFrameResources(VansFrameSubmitNode& node,
		VkPipelineStageFlags stages)
	{
		constexpr std::pair<const char*, VansVKSSGI::Image> images[] = {
			{"SSGIResult", VansVKSSGI::Image::Result},
            {"SSGISplitReferenceRaw",VansVKSSGI::Image::SplitReferenceRaw},
			{"SSGIProbeCacheRadiance", VansVKSSGI::Image::ProbeCacheRadiance},
            {"SSGIDirectionalRadianceB",VansVKSSGI::Image::DirectionalRadianceB},
            {"SSGIDirectionalIdentityA",VansVKSSGI::Image::DirectionalIdentityA},
            {"SSGIDirectionalIdentityB",VansVKSSGI::Image::DirectionalIdentityB},
            {"SSGIPartitionRadiance",VansVKSSGI::Image::PartitionRadiance},
            {"SSGIPartitionLeaves",VansVKSSGI::Image::PartitionLeaves},
            {"SSGIClipmapDirectionA",VansVKSSGI::Image::ClipmapDirectionA},
            {"SSGIClipmapDirectionB",VansVKSSGI::Image::ClipmapDirectionB},
            {"SSGIClipmapBaseline",VansVKSSGI::Image::ClipmapBaseline},
			{"SSGIProbeCacheSurface", VansVKSSGI::Image::ProbeCacheSurface},
			{"SSGITemporalA", VansVKSSGI::Image::TemporalA},
			{"SSGITemporalB", VansVKSSGI::Image::TemporalB},
			{"SSGISurfaceHistoryA", VansVKSSGI::Image::SurfaceHistoryA},
			{"SSGISurfaceHistoryB", VansVKSSGI::Image::SurfaceHistoryB},
			{"SSGIAtrousA", VansVKSSGI::Image::AtrousA},
			{"SSGIFilterResult", VansVKSSGI::Image::FilterResult}
		};
		for (const auto& [name, target] : images)
		{
			auto* image = m_SSGI.GetImage(target);
			if (image == nullptr)
				continue;
			const bool validationClear=m_SSGI.splitValidationEnabled &&
                (target==VansVKSSGI::Image::Result || target==VansVKSSGI::Image::SplitReferenceRaw);
            node.resources.push_back({name, stages|(validationClear?VK_PIPELINE_STAGE_TRANSFER_BIT:0u),
				VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | (validationClear?VK_ACCESS_TRANSFER_WRITE_BIT:0u),
				VK_IMAGE_LAYOUT_GENERAL, true, true, true, false,
				VansPhysicalResourceIdentity::ForImage(image->GetImage())});
		}
        if(m_SSGI.splitReconstruction)
        {
            const auto& mask=m_SSGI.splitFallbackMasks[GetFrameResourceSlot()];
            if(mask.GetNativeBuffer())node.resources.push_back({"SSGISplitFallbackMask",stages,
                VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT,VK_IMAGE_LAYOUT_UNDEFINED,false,true,true,false,
                VansPhysicalResourceIdentity::ForBuffer(mask.GetNativeBuffer())});
        }
        if(m_SSGI.splitValidationEnabled)
        {
            const auto& comparison=m_SSGI.splitComparisonStats[GetFrameResourceSlot()];
            if(comparison.GetNativeBuffer())node.resources.push_back({"SSGISplitComparisonStats",stages,
                VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT,VK_IMAGE_LAYOUT_UNDEFINED,false,true,true,false,
                VansPhysicalResourceIdentity::ForBuffer(comparison.GetNativeBuffer())});
            const auto& reference=m_SSGI.splitReferenceStats[GetFrameResourceSlot()];
            if(reference.GetNativeBuffer())node.resources.push_back({"SSGISplitReferenceStats",stages,
                VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT,VK_IMAGE_LAYOUT_UNDEFINED,false,true,true,false,
                VansPhysicalResourceIdentity::ForBuffer(reference.GetNativeBuffer())});
        }
        const auto& stats=m_SSGI.directionalStats[GetFrameResourceSlot()];
        if(stats.GetNativeBuffer())node.resources.push_back({"SSGIDirectionalStats",stages,
            VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT,VK_IMAGE_LAYOUT_UNDEFINED,false,true,true,false,
            VansPhysicalResourceIdentity::ForBuffer(stats.GetNativeBuffer())});
        const auto& clipmapStats=m_SSGI.clipmapStats[GetFrameResourceSlot()];
        if(clipmapStats.GetNativeBuffer())node.resources.push_back({"SSGIClipmapSamplingStats",stages,
            VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT,VK_IMAGE_LAYOUT_UNDEFINED,false,true,true,false,
            VansPhysicalResourceIdentity::ForBuffer(clipmapStats.GetNativeBuffer())});
        const auto& ssgi=m_SSGI;
        const auto slot=GetFrameResourceSlot();
        const auto appendHistoryBuffer=[&](const char* name,const VansVKBuffer& buffer,
            VkPipelineStageFlags extraStages,VkAccessFlags access,bool write)
        {
            if(buffer.GetNativeBuffer())node.resources.push_back({name,stages|extraStages,access,
                VK_IMAGE_LAYOUT_UNDEFINED,false,write,true,false,
                VansPhysicalResourceIdentity::ForBuffer(buffer.GetNativeBuffer())});
        };
        appendHistoryBuffer("SSGILightingInput",ssgi.lightingInputs[slot],VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT|VK_ACCESS_UNIFORM_READ_BIT,true);
        appendHistoryBuffer("SSGIHistoryParameters",ssgi.temporalParams[slot],0,
            VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_UNIFORM_READ_BIT,true);
        const auto responseTarget=ssgi.history.WriteIndex();
        appendHistoryBuffer("SSGILightingResponsePrevious",ssgi.lightingResponses[1u-responseTarget],0,
            VK_ACCESS_SHADER_READ_BIT,false);
        appendHistoryBuffer("SSGILightingResponseCurrent",ssgi.lightingResponses[responseTarget],0,
            VK_ACCESS_SHADER_WRITE_BIT,true);
	}

	void VansVKDevice::AppendVideoResources(VansFrameSubmitNode& node,
		VkPipelineStageFlags stages, bool uploads, bool rectLights)
	{
		if (!m_Scene) return;
		auto* rectArray = rectLights && !m_CurrentRenderSceneSnapshot.rectLightVideos.empty()
			? m_Scene->GetRectLightRenderResources().EmissiveArray()
			: nullptr;
		m_Scene->GetVideoManager()->AppendFrameResources(node, rectArray, stages, uploads);
	}

	void VansVKDevice::AppendTileLightBuffers(VansFrameSubmitNode& node,
		VkPipelineStageFlags stages, VkAccessFlags access, bool write)
	{
		const auto appendBuffer = [&](const char* name, VkBuffer buffer)
		{
			if (buffer != VK_NULL_HANDLE)
				node.resources.push_back({ name, stages, access,
					VK_IMAGE_LAYOUT_UNDEFINED, false, write, true, false,
					VansPhysicalResourceIdentity::ForBuffer(buffer) });
		};
		const auto lists = m_TileLightLists.GetReadBindings(GetFrameResourceSlot());
		appendBuffer("TileLightGridBuffer", lists.header.buffer);
		appendBuffer("TileLightIndexBuffer", lists.indices.buffer);
	}

	void VansVKDevice::AppendGIReceiverBuffers(VansFrameSubmitNode& node,
		VkPipelineStageFlags stages, VkAccessFlags access, bool includeBias)
	{
		if (!m_GIReceiverVisibility.enabled) return;
		const VkBuffer excludedBuffer = includeBias ? VK_NULL_HANDLE : m_GIReceiverVisibility.bias.GetNativeBuffer();
		m_GIReceiverVisibility.ForEachMutableBuffer(
			[&](const char* name, VkBuffer buffer)
			{
				if (buffer != VK_NULL_HANDLE && buffer != excludedBuffer)
					node.resources.push_back({ name, stages, access,
						VK_IMAGE_LAYOUT_UNDEFINED, false, true, true, false,
						VansPhysicalResourceIdentity::ForBuffer(buffer) });
			});
	}

    void VansVKDevice::AppendGIReceiverBiasBuffer(VansFrameSubmitNode& node,
        VkPipelineStageFlags stages, VkAccessFlags access, bool write)
    {
        const VkBuffer buffer = m_GIReceiverVisibility.bias.GetNativeBuffer();
        if (buffer != VK_NULL_HANDLE)
            node.resources.push_back({"GIReceiverVisibilityBias", stages, access,
                VK_IMAGE_LAYOUT_UNDEFINED, false, write, true, false,
                VansPhysicalResourceIdentity::ForBuffer(buffer)});
    }

	void VansVKDevice::AppendPhysicalImage(VansFrameSubmitNode& node,
		const char* name, VkImage image, VkPipelineStageFlags stages,
		VkAccessFlags access, bool write)
	{
		if (image != VK_NULL_HANDLE)
			node.resources.push_back({ name, stages, access,
				VK_IMAGE_LAYOUT_GENERAL, true, write, true, false,
				VansPhysicalResourceIdentity::ForImage(image) });
	}

	void VansVKDevice::AppendSSRResources(
		VansFrameSubmitNode& node, VkPipelineStageFlags stages, VkAccessFlags access)
	{
		if (!m_Scene || !IsFramePassEnabled(m_CurrentFramePlan, VansRenderPassNames::SSR))
			return;
		for (const auto& [name, image] : m_SSR.Images())
			if (image)
				AppendPhysicalImage(node, name, image->GetImage(), stages, access, true);
	}

	void VansVKDevice::AppendNearMediaWrites(
		VansFrameSubmitNode& node, VkPipelineStageFlags stages, VkAccessFlags access)
	{
		auto* media = m_Scene ? m_Scene->GetNearMediaSystem() : nullptr;
		if (media == nullptr)
			return;
		const auto images = media->GetResourceImages();
		AppendPhysicalImage(node, "NearMediaRawInjection", images.rawInjection, stages, access, true);
		AppendPhysicalImage(node, "NearMediaMaterialScattering", images.materialScatteringExtinction, stages, access, true);
		AppendPhysicalImage(node, "NearMediaMaterialLighting", images.materialLightingPhaseCloud, stages, access, true);
		AppendPhysicalImage(node, "NearMediaMaterialEmissive", images.materialEmissiveWeight, stages, access, true);
		AppendPhysicalImage(node, "NearMediaParticleActivity0", images.volumetricParticleActivity[0], stages, access, true);
		AppendPhysicalImage(node, "NearMediaParticleActivity1", images.volumetricParticleActivity[1], stages, access, true);
		AppendPhysicalImage(node, "NearMediaInjection0", images.injection[0], stages, access, true);
		AppendPhysicalImage(node, "NearMediaInjection1", images.injection[1], stages, access, true);
		AppendPhysicalImage(node, "NearMediaScattering", images.scattering, stages, access, true);
		AppendPhysicalImage(node, "NearMediaOpticalDepth", images.opticalDepth, stages, access, true);
	}

	void VansVKDevice::AppendNearMediaReads(
		VansFrameSubmitNode& node, VkPipelineStageFlags stages, VkAccessFlags access)
	{
		auto* media = m_Scene ? m_Scene->GetNearMediaSystem() : nullptr;
		if (media == nullptr)
			return;
		const auto images = media->GetResourceImages();
		AppendPhysicalImage(node, "NearMediaInjection0", images.injection[0], stages, access, false);
		AppendPhysicalImage(node, "NearMediaInjection1", images.injection[1], stages, access, false);
		AppendPhysicalImage(node, "NearMediaScattering", images.scattering, stages, access, false);
		AppendPhysicalImage(node, "NearMediaOpticalDepth", images.opticalDepth, stages, access, false);
	}

	void VansVKDevice::AppendCloudViewResources(
		VansFrameSubmitNode& node, VkPipelineStageFlags stages, VkAccessFlags access)
	{
		auto* clouds = m_Scene ? m_Scene->GetVolumetricCloudSystem() : nullptr;
		if (clouds == nullptr)
			return;
		const auto images = clouds->GetViewResourceImages();
		const bool write = (access & (VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_MEMORY_WRITE_BIT)) != 0;
		AppendPhysicalImage(node, "CloudRadiance", images.radiance, stages, access, write);
		AppendPhysicalImage(node, "CloudDepth", images.depth, stages, access, write);
		AppendPhysicalImage(node, "CloudOpticalDepth", images.opticalDepth, stages, access, write);
	}

	void VansVKDevice::AppendWaterResources(VansFrameSubmitNode& node)
	{
		if (!m_StartupResources.features.water) return;
		if (m_Scene == nullptr || IsIsolatedDeferredDebugOutput(m_CurrentRenderSceneSnapshot))
			return;
		auto* passes = VansRenderPassManager::GetInstance();
		const bool coverage = IsFramePassEnabled(m_CurrentFramePlan, VansRenderPassNames::WaterGBuffer);
		const bool background = IsFramePassEnabled(m_CurrentFramePlan, VansRenderPassNames::WaterSceneColorPyramidPrepare);
		const bool effects = IsFramePassEnabled(m_CurrentFramePlan, VansRenderPassNames::WaterPreCompute);
		const bool composite = IsFramePassEnabled(m_CurrentFramePlan, VansRenderPassNames::WaterCompositePreAtmosphere);
		const auto append = [&node](const char* name, VkImage image, bool write,
			VkImageLayout layout)
		{
			if (image == VK_NULL_HANDLE)
				return;
			const VkAccessFlags access = VK_ACCESS_MEMORY_READ_BIT |
				static_cast<VkAccessFlags>(write ? VK_ACCESS_MEMORY_WRITE_BIT : 0u);
			node.resources.push_back({ name, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
				access,
				layout, true, write, true, false,
				VansPhysicalResourceIdentity::ForImage(image) });
		};
		if (background)
			append("WaterBackgroundPyramid", passes->GetWaterBackgroundPyramid().GetImage(), true,
				VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
		auto* water = m_Scene->GetWaterSystem();
		if (water == nullptr || !water->IsInitialized())
			return;
		const auto images = water->GetResourceImages();
		if (coverage)
		{
			append("WaterWaveDisplacement", images.waveDisplacement, true, VK_IMAGE_LAYOUT_GENERAL);
			append("WaterWaveDerivative", images.waveDerivative, true, VK_IMAGE_LAYOUT_GENERAL);
			append("WaterFlowMap", images.flowMap, true, VK_IMAGE_LAYOUT_GENERAL);
			append("WaterFFTSpectrum", images.fftSpectrum, true, VK_IMAGE_LAYOUT_GENERAL);
			append("WaterFFTPing", images.fftPing, true, VK_IMAGE_LAYOUT_GENERAL);
			append("WaterFFTPong", images.fftPong, true, VK_IMAGE_LAYOUT_GENERAL);
		}
		if (coverage || effects || composite)
		{
			append("WaterGBufNormal", passes->GetWaterGBufNormal().GetImage(), coverage,
				VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
			append("WaterGBufScatter", passes->GetWaterGBufScatter().GetImage(), coverage,
				VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
			append("WaterGBufAbsorption", passes->GetWaterGBufAbsorption().GetImage(), coverage,
				VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
			append("WaterGBufLinearDepth", passes->GetWaterGBufLinearDepth().GetImage(), coverage,
				VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
		}
		if (!background && (effects || composite))
			append("WaterBackgroundPyramid", passes->GetWaterBackgroundPyramid().GetImage(), false,
				VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
		if (effects || composite)
		{
			append("WaterReflection", images.reflection, effects, VK_IMAGE_LAYOUT_GENERAL);
			append("WaterRefraction", images.refraction, effects, VK_IMAGE_LAYOUT_GENERAL);
			append("WaterThickness", images.thickness, effects, VK_IMAGE_LAYOUT_GENERAL);
			append("WaterVolumeRawColor", images.volumeRawColor, effects, VK_IMAGE_LAYOUT_GENERAL);
			append("WaterVolumeRawTransmittance", images.volumeRawTransmittance, effects, VK_IMAGE_LAYOUT_GENERAL);
			append("WaterVolumeRawDepth", images.volumeRawDepth, effects, VK_IMAGE_LAYOUT_GENERAL);
			append("WaterVolumeColor", images.volumeColor, effects, VK_IMAGE_LAYOUT_GENERAL);
			append("WaterVolumeTransmittance", images.volumeTransmittance, effects, VK_IMAGE_LAYOUT_GENERAL);
			append("WaterVolumeDepth", images.volumeDepth, effects, VK_IMAGE_LAYOUT_GENERAL);
		}
	}

	void VansVKDevice::AppendOverlaySampledImages(VansFrameSubmitNode& node)
	{
		for (std::size_t index = 0; index < m_OverlaySampledImages.size(); ++index)
		{
			const OverlaySampledImage& resource = m_OverlaySampledImages[index];
			node.resources.push_back({ "EditorOverlayImage." + std::to_string(index),
				resource.stages, resource.access,
				resource.layout, true, resource.write, true, false,
				VansPhysicalResourceIdentity::ForImage(resource.image) });
		}
	}

	void VansVKDevice::AppendPostProcessWrites(VansFrameSubmitNode& node, bool scene, bool display)
	{
		if (!m_Scene || !m_Scene->IsSceneReady())
			return;
        const bool isolatedDebug = IsIsolatedDeferredDebugOutput(m_CurrentRenderSceneSnapshot);
        const bool post = display && IsFramePassEnabled(m_CurrentFramePlan, VansRenderPassNames::DisplayPostProcess);
        const bool upscale = display && IsFramePassEnabled(m_CurrentFramePlan, VansRenderPassNames::TemporalUpscale);
        constexpr auto compute = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
        const VkPipelineStageFlags fragment = post ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT : 0u;
        if (post || upscale)
        {
            auto* passes = VansRenderPassManager::GetInstance();
            auto* temporal = m_TemporalSurface.Published() ? &m_TemporalSurface.Images(GetFrameResourceSlot()) : nullptr;
            const auto target = GetCurrentGBufferTargetSlot();
            const auto sampled = [&](const char* name, VansVKImage& image, VkImageLayout layout, VkPipelineStageFlags stages)
            {
                if (image.GetImage() && stages)
                    node.resources.push_back({name, stages, VK_ACCESS_SHADER_READ_BIT, layout, true, false, true, false,
                        VansPhysicalResourceIdentity::ForImage(image.GetImage())});
            };
            // Match the actual sampled inputs used by the upscaler and the later display pass.
            const auto stages = fragment | (upscale ? compute : 0u);
            sampled(temporal ? "TemporalSurfaceDepth" : "Depth", temporal ? temporal->depth : passes->GetDepth(target),
                temporal ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, stages);
            sampled("Normal", passes->GetNormal(target), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, fragment);
            sampled(temporal ? "TemporalSurfaceMotion" : "MotionVector", temporal ? temporal->motion : passes->GetMotionVector(target),
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, stages);
        }
        if (scene && IsFramePassEnabled(m_CurrentFramePlan, VansRenderPassNames::DepthOfFieldPrepare) &&
			!isolatedDebug && m_CurrentRenderSceneSnapshot.postProcess.enableDepthOfField)
		{
			if (auto* dof = m_DepthOfField.Result())
				AppendPhysicalImage(node, VansVKDepthOfField::ResultName, dof->GetImage(),
					VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, true);
		}
		if (!display || !IsFramePassEnabled(m_CurrentFramePlan, VansRenderPassNames::ExposureBloom))
			return;
        const auto exposure = m_Exposure.Images();
        constexpr auto readWrite = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        const auto& settings = m_CurrentRenderSceneSnapshot.postProcess;
        const bool local = settings.exposure.m_EnableLocalExposure;
        if ((settings.enableAutoExposure || local) && exposure.luminance)
            AppendPhysicalImage(node, "Runtime.PostProcess.Exposure.Luminance", exposure.luminance->GetImage(),
                compute | (local ? fragment : 0u), readWrite, true);
        if (exposure.currentEV)
            AppendPhysicalImage(node, "Runtime.PostProcess.Exposure.Current", exposure.currentEV->GetImage(),
                compute | (settings.enableAutoExposure ? fragment : 0u),
                settings.enableAutoExposure ? readWrite : VK_ACCESS_SHADER_WRITE_BIT, true);
        if (exposure.multiplier)
            AppendPhysicalImage(node, "Runtime.Upscaler.ExposureMultiplier", exposure.multiplier->GetImage(),
                compute, upscale ? readWrite : VK_ACCESS_SHADER_WRITE_BIT, true);
        if (isolatedDebug || !settings.enableBloom)
            return;
        const auto* result = GetBloomResult();
        for (const auto& [name, image] : m_Bloom.Images())
        {
            if (image)
                AppendPhysicalImage(node, name, image->GetImage(),
                    compute | (image == result ? fragment : 0u), readWrite, true);
        }
	}

	void VansVKDevice::AppendFSRMaskWrites(VansFrameSubmitNode& node)
	{
		if (CurrentFrameContext().fsrReactiveMaskWritten)
			AppendPhysicalImage(node, "FSRReactiveMask", m_FSRController.GetReactiveMaskImage().GetImage(),
				VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, true);
        const auto compositionWrite = CurrentFrameContext().fsrCompositionWrite;
        if (compositionWrite != VansFSRCompositionWrite::None)
        {
            const bool merged = compositionWrite == VansFSRCompositionWrite::Compute;
            AppendPhysicalImage(node,"FSRTransparencyAndComposition",
                m_FSRController.GetTransparencyAndCompositionImage().GetImage(),
                merged ? VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT : VK_PIPELINE_STAGE_TRANSFER_BIT,
                merged ? VK_ACCESS_SHADER_WRITE_BIT : VK_ACCESS_TRANSFER_WRITE_BIT,true);
        }
	}
	void VansVKDevice::AppendOpaqueTemporalResources(VansFrameSubmitNode& node,bool gbuffer,bool resolve)
	{
	    auto* passes=VansRenderPassManager::GetInstance();
	    resolve &= m_StartupResources.features.temporalUpscaling;
    if(!passes || (!gbuffer&&!resolve))return;
	    const auto slot=GetCurrentGBufferTargetSlot();
	    const auto stages=(gbuffer?VK_PIPELINE_STAGE_TRANSFER_BIT|VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT:0u)|
	        (resolve?VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT:0u);
	    const auto access=(gbuffer?VK_ACCESS_TRANSFER_WRITE_BIT|VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT:0u)|
	        (resolve?VK_ACCESS_SHADER_READ_BIT:0u);
	    if(passes->GetOpaqueTemporalHints(slot).GetImage()) node.resources.push_back({"OpaqueTemporalHints",stages,access,VK_IMAGE_LAYOUT_GENERAL,true,gbuffer,true,false,
	        VansPhysicalResourceIdentity::ForImage(passes->GetOpaqueTemporalHints(slot).GetImage())});
	    if(resolve)node.resources.push_back({"OpaqueTemporalReactive",VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
	        VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT,VK_IMAGE_LAYOUT_GENERAL,true,true,false,false,
	        VansPhysicalResourceIdentity::ForImage(passes->GetOpaqueTemporalReactive(slot).GetImage())});
	}

}
