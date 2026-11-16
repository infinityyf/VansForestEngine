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
		VansMaterialManager* materials, VkPipelineStageFlags stages)
	{
		if (materials == nullptr)
			return;
		constexpr std::pair<const char*, const char*> images[] = {
			{"SSGIResult", VansVKSSGI::TextureResult},
            {"SSGISplitReferenceRaw",VansVKSSGI::TextureSplitReferenceRaw},
			{"SSGIProbeCacheRadiance", VansVKSSGI::TextureProbeCacheRadiance},
            {"SSGIDirectionalRadianceB",VansVKSSGI::TextureDirectionalRadianceB},
            {"SSGIDirectionalIdentityA",VansVKSSGI::TextureDirectionalIdentityA},
            {"SSGIDirectionalIdentityB",VansVKSSGI::TextureDirectionalIdentityB},
            {"SSGIPartitionRadiance",VansVKSSGI::TexturePartitionRadiance},
            {"SSGIPartitionLeaves",VansVKSSGI::TexturePartitionLeaves},
			{"SSGIProbeCacheSurface", VansVKSSGI::TextureProbeCacheSurface},
			{"SSGITemporalA", VansVKSSGI::TextureTemporalA},
			{"SSGITemporalB", VansVKSSGI::TextureTemporalB},
			{"SSGIMomentsA", VansVKSSGI::TextureMomentsA},
			{"SSGIMomentsB", VansVKSSGI::TextureMomentsB},
			{"SSGISurfaceHistoryA", VansVKSSGI::TextureSurfaceHistoryA},
			{"SSGISurfaceHistoryB", VansVKSSGI::TextureSurfaceHistoryB},
			{"SSGIAtrousA", VansVKSSGI::TextureAtrousA},
			{"SSGIFilterResult", VansVKSSGI::TextureFilterResult}
		};
		for (const auto& [name, runtimeName] : images)
		{
			auto* texture = materials->GetRuntimeRenderTexture(runtimeName);
			if (texture == nullptr)
				continue;
			const bool validationClear=materials->m_SSGI.splitValidationEnabled &&
                (runtimeName==VansVKSSGI::TextureResult || runtimeName==VansVKSSGI::TextureSplitReferenceRaw);
            node.resources.push_back({name, stages|(validationClear?VK_PIPELINE_STAGE_TRANSFER_BIT:0u),
				VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | (validationClear?VK_ACCESS_TRANSFER_WRITE_BIT:0u),
				VK_IMAGE_LAYOUT_GENERAL, true, true, true, false,
				VansPhysicalResourceIdentity::ForImage(texture->GetImage().GetImage())});
		}
        if(materials->m_SSGI.splitReconstruction)
        {
            const auto& mask=materials->m_SSGI.splitFallbackMasks[GetFrameResourceSlot()];
            if(mask.GetNativeBuffer())node.resources.push_back({"SSGISplitFallbackMask",stages,
                VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT,VK_IMAGE_LAYOUT_UNDEFINED,false,true,true,false,
                VansPhysicalResourceIdentity::ForBuffer(mask.GetNativeBuffer())});
        }
        if(materials->m_SSGI.splitValidationEnabled)
        {
            const auto& comparison=materials->m_SSGI.splitComparisonStats[GetFrameResourceSlot()];
            if(comparison.GetNativeBuffer())node.resources.push_back({"SSGISplitComparisonStats",stages,
                VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT,VK_IMAGE_LAYOUT_UNDEFINED,false,true,true,false,
                VansPhysicalResourceIdentity::ForBuffer(comparison.GetNativeBuffer())});
            const auto& reference=materials->m_SSGI.splitReferenceStats[GetFrameResourceSlot()];
            if(reference.GetNativeBuffer())node.resources.push_back({"SSGISplitReferenceStats",stages,
                VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT,VK_IMAGE_LAYOUT_UNDEFINED,false,true,true,false,
                VansPhysicalResourceIdentity::ForBuffer(reference.GetNativeBuffer())});
        }
        const auto& stats=materials->m_SSGI.directionalStats[GetFrameResourceSlot()];
        if(stats.GetNativeBuffer())node.resources.push_back({"SSGIDirectionalStats",stages,
            VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT,VK_IMAGE_LAYOUT_UNDEFINED,false,true,true,false,
            VansPhysicalResourceIdentity::ForBuffer(stats.GetNativeBuffer())});
        const auto& ssgi=materials->m_SSGI;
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
			? m_Scene->GetMaterialManager()->GetRuntimeRenderTexture(VansMaterialManager::RT_RECT_LIGHT_EMISSIVE)
			: nullptr;
		m_Scene->GetVideoManager()->AppendFrameResources(node, rectArray, stages, uploads);
	}

	void VansVKDevice::AppendTileLightBuffers(VansFrameSubmitNode& node,
		VkPipelineStageFlags stages, VkAccessFlags access, bool write)
	{
		const VansMaterialManager* materials = m_Scene ? m_Scene->GetMaterialManager() : nullptr;
		if (materials == nullptr)
			return;
		const auto appendBuffer = [&](const char* name, const VansVKBuffer& buffer)
		{
			if (buffer.GetNativeBuffer() != VK_NULL_HANDLE)
				node.resources.push_back({ name, stages, access,
					VK_IMAGE_LAYOUT_UNDEFINED, false, write, true, false,
					VansPhysicalResourceIdentity::ForBuffer(buffer.GetNativeBuffer()) });
		};
		const auto& frame = materials->m_TileLightFrames[GetFrameResourceSlot()];
		appendBuffer("TileLightGridBuffer", frame.header);
		appendBuffer("TileLightIndexBuffer", frame.indices);
	}

	void VansVKDevice::AppendGIReceiverBuffers(VansFrameSubmitNode& node,
		VkPipelineStageFlags stages, VkAccessFlags access, bool includeBias)
	{
		const auto* materials = m_Scene ? m_Scene->GetMaterialManager() : nullptr;
		if (materials == nullptr || !materials->m_GIReceiverVisibility.enabled)
			return;
		materials->m_GIReceiverVisibility.ForEachMutableBuffer(
			[&](const char* name, VkBuffer buffer)
			{
                if (!includeBias && buffer == materials->m_GIReceiverVisibility.bias.GetNativeBuffer()) return;
				if (buffer != VK_NULL_HANDLE)
					node.resources.push_back({ name, stages, access,
						VK_IMAGE_LAYOUT_UNDEFINED, false, true, true, false,
						VansPhysicalResourceIdentity::ForBuffer(buffer) });
			});
	}

    void VansVKDevice::AppendGIReceiverBiasBuffer(VansFrameSubmitNode& node,
        VkPipelineStageFlags stages, VkAccessFlags access, bool write)
    {
        const auto* materials = m_Scene ? m_Scene->GetMaterialManager() : nullptr;
        if (!materials) return;
        const VkBuffer buffer = materials->m_GIReceiverVisibility.bias.GetNativeBuffer();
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
		auto* materials = m_Scene->GetMaterialManager();
		if (!materials)
			return;
		constexpr const char* names[] = {
			VansMaterialManager::RT_SSR_HIT_DISTANCE,
			VansMaterialManager::RT_SSR_RESULT,
			VansMaterialManager::RT_SSRAA_RESULT_A,
			VansMaterialManager::RT_SSRAA_RESULT_B,
			VansMaterialManager::RT_SSR_SURFACE_A,
			VansMaterialManager::RT_SSR_SURFACE_B,
			VansMaterialManager::RT_SSRAA_RESULT
		};
		for (const char* name : names)
			if (auto* texture = materials->GetRuntimeRenderTexture(name))
				AppendPhysicalImage(node, name, texture->GetImage().GetImage(), stages, access, true);
		const auto appendBuffer = [&](const char* name, const VansVKBuffer& buffer)
		{
			if (buffer.GetNativeBuffer() != VK_NULL_HANDLE)
				node.resources.push_back({ name, stages, access,
					VK_IMAGE_LAYOUT_UNDEFINED, false, true, true, false,
					VansPhysicalResourceIdentity::ForBuffer(buffer.GetNativeBuffer()) });
		};
		appendBuffer("SSRRayList", materials->m_SSRRayListBuffer);
		appendBuffer("SSRTraceControl", materials->m_SSRTraceControlBuffer);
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
		AppendPhysicalImage(node, "CloudRadiancePhysical", images.radiance, stages, access, write);
		AppendPhysicalImage(node, "CloudDepthPhysical", images.depth, stages, access, write);
		AppendPhysicalImage(node, "CloudOpticalDepthPhysical", images.opticalDepth, stages, access, write);
	}

    void VansVKDevice::AppendViewBackgroundSnapshot(VansFrameSubmitNode& node)
    {
        const auto& view=m_SceneColorSnapshotPublications[static_cast<std::size_t>(SceneColorSnapshotStage::ViewBackground)];
        if(view.target==VK_NULL_HANDLE) return;
        node.resources.push_back({"ViewBackground",VK_PIPELINE_STAGE_TRANSFER_BIT|VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT|VK_ACCESS_SHADER_READ_BIT,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            true,true,false,false,VansPhysicalResourceIdentity::ForImage(view.target)});
    }

	void VansVKDevice::AppendWaterResources(VansFrameSubmitNode& node)
	{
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
		auto* materials = m_Scene->GetMaterialManager();
		if (materials == nullptr)
			return;
		const auto append = [&](const char* name)
		{
			if (auto* texture = materials->GetRuntimeRenderTexture(name))
				AppendPhysicalImage(node, name, texture->GetImage().GetImage(),
					VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, true);
		};
		const bool isolatedDebug = IsIsolatedDeferredDebugOutput(m_CurrentRenderSceneSnapshot);
		if (scene && IsFramePassEnabled(m_CurrentFramePlan, VansRenderPassNames::DepthOfFieldPrepare) &&
			!isolatedDebug && m_CurrentRenderSceneSnapshot.postProcess.enableDepthOfField)
			append(VansMaterialManager::RT_DOF_RESULT);
		if (!display || !IsFramePassEnabled(m_CurrentFramePlan, VansRenderPassNames::ExposureBloom))
			return;
		if (m_CurrentRenderSceneSnapshot.postProcess.enableAutoExposure)
			append(VansMaterialManager::RT_EXPOSURE_LUMINANCE);
		append(VansMaterialManager::RT_EXPOSURE_CURRENT);
		append(VansMaterialManager::RT_UPSCALER_EXPOSURE);
		if (isolatedDebug || !m_CurrentRenderSceneSnapshot.postProcess.enableBloom)
			return;
		constexpr const char* bloomImages[] = {
			VansMaterialManager::RT_BLOOM_PREFILTER,
			VansMaterialManager::RT_BLOOM_MIP0,
			VansMaterialManager::RT_BLOOM_MIP1,
			VansMaterialManager::RT_BLOOM_MIP2,
			VansMaterialManager::RT_BLOOM_MIP3,
			VansMaterialManager::RT_BLOOM_UP_MIP0,
			VansMaterialManager::RT_BLOOM_UP_MIP1,
			VansMaterialManager::RT_BLOOM_UP_MIP2,
			VansMaterialManager::RT_BLOOM_BASE,
			VansMaterialManager::RT_BLOOM_RESULT
		};
		for (const char* name : bloomImages)
			append(name);
	}

	void VansVKDevice::AppendHairDebugWrite(VansFrameSubmitNode& node)
	{
		if (CurrentFrameContext().hairDebugPreviewWritten)
			AppendPhysicalImage(node, "HairDebugPreview", m_HairDebugImage.GetImage(),
				VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, true);
	}

	void VansVKDevice::AppendFSRMaskWrites(VansFrameSubmitNode& node)
	{
		if (CurrentFrameContext().fsrReactiveMaskWritten)
			AppendPhysicalImage(node, "FSRReactiveMask", m_FSRController.GetReactiveMaskImage().GetImage(),
				VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, true);
        if (CurrentFrameContext().fsrTransparencyMaskWritten)
        {
            const bool merged=UsesTemporalSurfaceOutputs() && CurrentFrameContext().fsrReactiveMaskWritten;
            AppendPhysicalImage(node,"FSRTransparencyAndComposition",
                m_FSRController.GetTransparencyAndCompositionImage().GetImage(),
                merged ? VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT : VK_PIPELINE_STAGE_TRANSFER_BIT,
                merged ? VK_ACCESS_SHADER_WRITE_BIT : VK_ACCESS_TRANSFER_WRITE_BIT,true);
        }
	}
}
