#include "VansVKDevice.h"
#include "../VansScene.h"
#include "../VansCamera.h"
#include "../VansMaterial.h"
#include "VansVKCommandBuffer.h"
#include "VansRenderPass.h"
#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "../../Util/VansProfiler.h"
#include "../GICore/VansGIFrameCost.h"
#include "../../Util/VansLog.h"
#include <stdexcept>

namespace VansGraphics
{
    bool VansVKDevice::PrepareGIResourceCandidate(const VansGISettings& settings,const VansRayTracingGeometry& geometry,
        const std::shared_ptr<const VansGIVoxelMaterialInputs>& materials)
	{
		if (!m_Scene) return false;
        auto* materialManager=m_Scene->GetMaterialManager();
        VansVKSSGI candidateSSGI;
        VansRuntimeRenderTextureManager candidateTextures;
        bool replacingSSGI=false;
		try
		{
            replacingSSGI=materialManager && (!materialManager->m_SSGI.shader ||
                materialManager->m_SSGI.directional!=(settings.mode==VansGIMode::FixedWorldDDGI) ||
                materialManager->m_SSGI.partitioned!=(settings.mode==VansGIMode::FixedWorldDDGI&&!settings.fullAngularScreenReference));
            if(replacingSSGI)candidateSSGI.Initialize(*this,m_MaintenanceGraphicsCommandBuffer,candidateTextures,
                settings,m_RenderWidth,m_RenderHeight,false);
            if (!rayTracingContext.CreateRayTracingResource(this, &m_MaintenanceGraphicsCommandBuffer, m_Scene, geometry, settings, materials))
            {
                if(replacingSSGI)candidateSSGI.Destroy(m_VansVKLogicDevice,candidateTextures);
                if(materialManager)materialManager->m_SSGI.RefreshMemory(materialManager->m_RuntimeRenderTextureManager);
                return false;
            }
            if(replacingSSGI)
            {
                materialManager->m_SSGI.CommitReplacement(m_VansVKLogicDevice,candidateSSGI,candidateTextures,
                    materialManager->m_RuntimeRenderTextureManager);
                replacingSSGI=false;
            }
            return true;
        }
        catch(const std::exception& error)
        {
            if(replacingSSGI)candidateSSGI.Destroy(m_VansVKLogicDevice,candidateTextures);
            if(materialManager)materialManager->m_SSGI.RefreshMemory(materialManager->m_RuntimeRenderTextureManager);
            VANS_LOG_ERROR("[GI] Candidate preparation failed: "<<error.what());return false;
        }
    }

	bool VansVKDevice::ApplyGISettingsAtSafePoint(const VansGISettings& settings,
        const std::shared_ptr<const VansGIVoxelMaterialInputs>& materials, bool forceRebuild)
	{
		if (!m_Scene) return false;
		try
		{
			const auto& applied = rayTracingContext.GetAppliedSettings();
			const bool screenHistoryChanged = settings.mode == VansGIMode::FixedWorldDDGI &&
                (applied.fullAngularWorldFallbackReference != settings.fullAngularWorldFallbackReference ||
                    applied.screenProbeHardwareTraceDistance != settings.screenProbeHardwareTraceDistance);
			const bool rebuild = forceRebuild ||
				!GISettingsResourceLayoutEquals(applied, settings);
			if (rebuild)
			{
                if(!PrepareGIResourceCandidate(settings,m_Scene->GetRayTracingGeometry(),materials))return false;
				if (auto* materials = m_Scene->GetMaterialManager())
				{
					materials->m_AmbientSkyCache.Destroy(m_VansVKLogicDevice, materials->m_RuntimeRenderTextureManager);
				}
				PrepareAmbientSkyCacheRenderData();
				SetupHairLightingDescriptors(VansRenderPassManager::GetInstance());
				// 新资源发布后才废弃消费者绑定；失败时旧光照和预览仍然有效。
				m_Scene->GetReflectionProbeSystem()->ReleaseGILightingBindings();
				if (auto* materials = m_Scene->GetMaterialManager()) materials->m_SSGI.history.Reset();
				ResetFeatureDescriptorSets();
				m_Scene->MarkRenderNodeDescriptorSetsDirty();
			}
			else rayTracingContext.UpdateGISettings(this, &m_MaintenanceGraphicsCommandBuffer, settings);
			UploadSSGIParams(settings);
            if (screenHistoryChanged && !rebuild)
                m_Scene->GetMaterialManager()->m_SSGI.history.Invalidate();
			return true;
		}
		catch (const std::exception& error)
		{
			VANS_LOG_ERROR("[GI] Settings preparation failed: " << error.what());
			return false;
		}
	}

	void VansVKDevice::ProcessPendingGISettings()
	{
		if (m_Scene == nullptr || !m_CurrentRenderSceneSnapshot.sceneReady ||
			!m_CurrentRenderSceneSnapshot.gi.prepared)
			return;

		const VansRenderGIFrameData& giFrame = m_CurrentRenderSceneSnapshot.gi;
		const bool rebuildProbeResources = giFrame.rebuildProbeResources ||
            rayTracingContext.NeedsResourceRebuild();
		const bool updateParams = giFrame.updateParameters;
		if (!rebuildProbeResources && !updateParams)
			return;

		// Both rebuilds and parameter-only edits replace the shared GI UBO that
		// already submitted frames may still read. Drain at this settings boundary.
		if (!WaitForDevice())
			throw std::runtime_error("Failed to retire GPU work before GI settings update");
		// 帧内仍只消费本帧快照。Inspector 的显式应用在渲染事务中报告失败；
		// 非交互场景准备失败必须显式终止，不能让新配置配上旧资源继续渲染。
		if (!ApplyGISettingsAtSafePoint(giFrame.settings, m_CurrentRenderSceneSnapshot.materials.voxelMaterials, rebuildProbeResources))
			throw std::runtime_error("Failed to apply the GI render snapshot");
	}

	void VansVKDevice::UpdateGITrace(VansVKCommandBuffer& computeCmd)
	{
        rayTracingContext.SetWorldViewCenter(m_CurrentRenderView.position);
        // 复用本帧相机上传已生成的 jitter；不重新推进序列或读取前端相机。
        const glm::vec2 temporalJitterNdc=m_CameraTemporalJitter.ndcOffset;
        rayTracingContext.SetProbeViewPrediction(m_CurrentRenderView.projection*m_CurrentRenderView.view,
            m_CurrentRenderView.position,temporalJitterNdc);
		VansMaterialManager* materialManager = m_Scene->GetMaterialManager();
		rayTracingContext.PrepareGIProbeUpdate(
			m_CurrentRenderSceneSnapshot.light, materialManager->m_SSGI.history,
            m_AsyncComputeEnabled ? CurrentFrameContext().giProbeUpdateFence : CurrentFrameContext().graphicsFence,
            m_GILightingContentChanges, GetFrameRecordingSerial());
        m_GILightingContentChanges = {};
        // Fixed-world Demand always sees a current header, even while RT is unready/disabled.
        if (m_CurrentRenderSceneSnapshot.features.usesFixedWorldGI)
            UpdateGIReceiverBias(computeCmd, false);
		const VkCommandBuffer commandBuffer = computeCmd.GetVKCommandBuffer();
		const Vans::VansGpuQueueLane queueLane = m_AsyncComputeEnabled
			? Vans::VansGpuQueueLane::Compute
			: Vans::VansGpuQueueLane::Graphics;
		{
			VANS_GPU_SCOPE_LANE(commandBuffer, GIProfileScope(GICostStage::ProbeTrace), queueLane);
			rayTracingContext.DispatchRayTracing(this, &computeCmd, m_Scene);
		}
	}

    void VansVKDevice::UpdateGIProbe(VansVKCommandBuffer& computeCmd)
    {
        // 追踪与照明可由不同命令缓冲提交，保留命中数据及上传的显式可见性。
        VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        ready.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
        ready.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        computeCmd.PipelineBarrier(
            VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, {ready});
        const auto queueLane = m_AsyncComputeEnabled
            ? Vans::VansGpuQueueLane::Compute : Vans::VansGpuQueueLane::Graphics;
        VANS_GPU_SCOPE_LANE(computeCmd.GetVKCommandBuffer(), GIProfileScope(GICostStage::ProbeUpdate), queueLane);
        rayTracingContext.UpdateGIProbe(this, &computeCmd, m_Scene->GetMaterialManager());
	}
}
