#include "VansVKDevice.h"
#include "VansVKMemoryAllocator.h"
#include "VansVKTextureStreaming.h"

#include "../BRDFData/VansLight.h"
#include "../VansScene.h"
#include "../VansMaterial.h"
#include "VansDescriptorSetLayouts.h"
#include "VansRenderPass.h"
#include "../VansRenderFrame.h"
#include "../../Util/VansProfiler.h"
#include "../../Util/VansLog.h"
#include <chrono>

bool VansGraphics::VansVKDevice::InitializeCameraFrameResources()
{
	if (m_CameraFrameResourcesReady)
		return true;

	for (VansFrameContextRingSlot& slot : m_FrameContextRingSlots)
	{
		if (!slot.cameraDataBuffer.CreatVulkanBuffer(
			m_VansVKLogicDevice,
			sizeof(m_CameraData),
			VK_FORMAT_R32_SFLOAT,
			VK_BUFFER_USAGE_TRANSFER_DST_BIT |
				VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT |
				VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT,
			VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT))
		{
			for (VansFrameContextRingSlot& allocated : m_FrameContextRingSlots)
				if (allocated.cameraDataBuffer.GetNativeBuffer() != VK_NULL_HANDLE)
					allocated.cameraDataBuffer.DestroyVulkanBuffer(m_VansVKLogicDevice);
			return false;
		}
	}
	m_CameraFrameResourcesReady = true;
	return true;
}

void VansGraphics::VansVKDevice::DestroyCameraFrameResources()
{
	if (!m_CameraFrameResourcesReady)
		return;

	for (VansFrameContextRingSlot& slot : m_FrameContextRingSlots)
		slot.cameraDataBuffer.DestroyVulkanBuffer(m_VansVKLogicDevice);
	m_CameraFrameResourcesReady = false;
}

bool VansGraphics::VansVKDevice::InitializeLightFrameResources()
{
	if (m_LightFrameResourcesReady)
		return true;
	const auto& limits = GetDeviceProperties().limits;
	const auto lightBytes = VansLightManager::GetLightBufferPayloadSize();
	const auto cookieBytes = sizeof(VansLightCookieGPU) * VANS_LIGHT_COOKIE_COUNT;
	if (lightBytes > limits.maxStorageBufferRange || cookieBytes > limits.maxStorageBufferRange ||
		VANS_MAX_RECT_EMISSION_TEXTURES > limits.maxImageArrayLayers)
	{
		VANS_LOG_ERROR("[LightAdmission] Vulkan light capacity unsupported: lightBytes=" << lightBytes
			<< " cookieBytes=" << cookieBytes << " storageLimit=" << limits.maxStorageBufferRange
			<< " emissionLayers=" << VANS_MAX_RECT_EMISSION_TEXTURES << " layerLimit=" << limits.maxImageArrayLayers);
		return false;
	}

	for (VansFrameContextRingSlot& slot : m_FrameContextRingSlots)
	{
		const bool lightReady = slot.lightDataBuffer.CreatVulkanBuffer(
			m_VansVKLogicDevice,
			VansLightManager::GetLightBufferPayloadSize(),
			VK_FORMAT_R32_SFLOAT,
			VK_BUFFER_USAGE_TRANSFER_DST_BIT |
				VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
				VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT,
			VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
		const bool cookieReady = lightReady && slot.lightCookieDataBuffer.CreatVulkanBuffer(
			m_VansVKLogicDevice, sizeof(VansLightCookieGPU) * VANS_LIGHT_COOKIE_COUNT,
			VK_FORMAT_R32_SFLOAT, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
			VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
		if (!cookieReady)
		{
			for (VansFrameContextRingSlot& allocated : m_FrameContextRingSlots)
			{
				if (allocated.lightCookieDataBuffer.GetNativeBuffer() != VK_NULL_HANDLE)
					allocated.lightCookieDataBuffer.DestroyVulkanBuffer(m_VansVKLogicDevice);
				if (allocated.lightDataBuffer.GetNativeBuffer() != VK_NULL_HANDLE)
					allocated.lightDataBuffer.DestroyVulkanBuffer(m_VansVKLogicDevice);
			}
			return false;
		}
	}
	m_LightFrameResourcesReady = true;
	return true;
}

void VansGraphics::VansVKDevice::DestroyLightFrameResources()
{
    m_GILightingContentChanges = {};
	if (!m_LightFrameResourcesReady)
		return;

    for (VansFrameContextRingSlot& slot : m_FrameContextRingSlots)
    {
        slot.lightCookieDataBuffer.DestroyVulkanBuffer(m_VansVKLogicDevice);
        slot.lightDataBuffer.DestroyVulkanBuffer(m_VansVKLogicDevice);
    }
    m_LightCookieDescriptors.clear();
    m_InvalidLightCookies.clear();
    m_LightCookieDescriptorSets.clear();
	m_LightFrameResourcesReady = false;
}

bool VansGraphics::VansVKDevice::UploadRenderLightFrameData(
	const VansRenderLightFrameData& frameData)
{
	const VkDeviceSize expectedSize = VansLightManager::GetLightBufferPayloadSize();
	VansVKBuffer& lightBuffer = CurrentFrameSlot().lightDataBuffer;
	std::vector<std::uint8_t> payload;
	if (!m_LightFrameResourcesReady || !frameData.IsComplete() ||
		lightBuffer.GetBufferSize() != expectedSize ||
		!VansLightManager::BuildRenderLightBufferPayload(
			frameData,
			m_PunctualShadowFrameState.GetGPUShadowData(),
			m_PunctualShadowFrameState.GetGPUShadowViews(),
			payload) ||
		payload.size() != static_cast<std::size_t>(expectedSize))
	{
		return false;
	}

    return UploadLightCookies(frameData.cookies) && lightBuffer.SetBufferData(payload.data(), 0, expectedSize) &&
        m_Scene && m_Scene->GetSkyLighting().UploadFrame(
            frameData.skyLighting, GetFrameResourceSlot());
}



VansGraphics::VansRenderSubmissionPrepareResult
VansGraphics::VansVKDevice::PrepareRenderSubmission(
	VansRenderFrameSubmission& submission)
{
	VANS_PROFILE_SCOPE("Render::PrepareSubmission", Vans::ProfileCategory::RenderPrepare);
	if (!m_RenderWorld.Apply(submission.MutationsBeforeFrame()))
	{
		m_HasCurrentRenderView = false;
		return {
			VansRenderSubmissionPrepareStatus::FatalProtocolViolation,
			"Render mutation batch violated stable-handle ordering or generation"
		};
	}

	const VansRenderFramePacket& frame = submission.Frame();
	VansVKMemoryAllocator::Get().BeginFrame();
	m_CurrentRenderView = frame.View();
    if (m_CameraRenderFrameIndex != 0 &&
        (m_CurrentRenderView.cameraIdentity != m_AcceptedCameraIdentity ||
         m_CurrentRenderView.cameraCutSerial != m_AcceptedCameraCutSerial))
    {
        m_CurrentRenderView.historyReset = m_CurrentRenderView.historyReset | VansRenderViewHistoryReset::CameraCut;
        m_UpscalerManager.GetHistory().RequestReset(VansUpscalerResetReason::CameraCut);
    }
	if (!submission.ConsumeSceneForRendering(m_CurrentRenderSceneSnapshot))
	{
		m_HasCurrentRenderView = false;
		return {
			VansRenderSubmissionPrepareStatus::FatalProtocolViolation,
			"Render scene snapshot was consumed more than once"
		};
	}
	m_CurrentRenderTiming = frame.Timing();
	const auto& transforms=m_CurrentRenderSceneSnapshot.transforms;
    if(m_IndexedTransformSceneEpoch!=m_CurrentRenderSceneSnapshot.sceneEpoch || m_IndexedTransformSource.size()!=transforms.size())
    {
        m_CurrentTransformKeys.clear(); m_CurrentTransformIndices.clear(); m_IndexedTransformSource.clear();
        m_IndexedTransformSceneEpoch=m_CurrentRenderSceneSnapshot.sceneEpoch;
    }
    transforms.ForEachChangedPage(m_IndexedTransformSource,[&](std::size_t first,const auto* values,std::size_t count) {
        for(std::size_t offset=0;offset<count;++offset)
        {
            const auto index=first+offset;
            if(index<m_IndexedTransformSource.size())
            {
                const auto old=m_IndexedTransformSource[index].proxy;
                if(old.index<m_CurrentTransformKeys.size() && m_CurrentTransformKeys[old.index]==MakeRenderProxyStableId(old) &&
                    m_CurrentTransformIndices[old.index]==index)
                {m_CurrentTransformKeys[old.index]=0;m_CurrentTransformIndices[old.index]=UINT32_MAX;}
            }
        }
        for(std::size_t offset=0;offset<count;++offset)
        {
            const auto proxy=values[offset].proxy;
            if(proxy.index>=m_CurrentTransformKeys.size())
            {
                m_CurrentTransformKeys.resize(std::size_t(proxy.index)+1,0);
                m_CurrentTransformIndices.resize(std::size_t(proxy.index)+1,UINT32_MAX);
            }
            m_CurrentTransformKeys[proxy.index]=MakeRenderProxyStableId(proxy);
            m_CurrentTransformIndices[proxy.index]=static_cast<std::uint32_t>(first+offset);
        }
    });
    m_IndexedTransformSource=transforms;
	m_HasCurrentRenderView = true;
	if (!m_CurrentRenderSceneSnapshot.sceneReady)
		m_MainCameraVisibilityState.Reset();
	if (m_TextureStreaming && m_CurrentRenderSceneSnapshot.sceneReady)
	{
		const auto now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
		m_TextureStreaming->PrepareFrame(m_CurrentRenderSceneSnapshot.textureDemand, now);
	}
    // Resource pixels publish before shadow jobs are selected; descriptor writes
    // still happen only after the owning native frame slot has retired.
    const auto changedMaterials=m_Scene && m_CurrentRenderSceneSnapshot.sceneReady
        ? m_Scene->GetMaterialManager()->ConsumeChangedMaterialContents() : std::vector<std::uint64_t>{};
    m_ShadowCasterStore.Publish(m_CurrentRenderSceneSnapshot);
    m_PunctualShadowFrameState.PreparePublishedFrame(m_CurrentRenderSceneSnapshot,frame.FrameId().Value()+1u,m_ShadowCasterStore,changedMaterials);
	m_CurrentPunctualShadowDrawPlan.clear();
    m_CurrentCascadeShadowDrawPlan.Clear();
    if(m_Scene && m_CurrentRenderSceneSnapshot.sceneReady)
    {
        m_Scene->PrepareWorldShadowInput(m_CurrentRenderSceneSnapshot,m_ShadowCasterStore);
        const auto& lights=m_CurrentRenderSceneSnapshot.light.directionalLights;
        if(!lights.empty())
        {
            {
                VANS_PROFILE_SCOPE("Shadow::PrepareCascadeVisibility",Vans::ProfileCategory::RenderPrepare);
                const auto& matrices=lights.front().m_ShadowMatrix;
                const std::array<VansRenderClipFrustum,kVansRenderBootstrapSettings.cascadeCount> frusta{
                    VansRenderClipFrustum(matrices[0]),VansRenderClipFrustum(matrices[1]),VansRenderClipFrustum(matrices[2])};
                const auto append=[&](std::size_t cascade,VansRenderProxyHandle proxy)
                {
                    const auto& sources=m_ShadowCasterStore.CascadeSources(proxy);
                    auto& output=m_CurrentCascadeShadowDrawPlan.cascades[cascade];
                    output.insert(output.end(),sources.begin(),sources.end());
                };
                for(std::size_t cascade=0;cascade<frusta.size();++cascade)
                {
                    m_RenderWorld.QueryStaticBounds(frusta[cascade],VansRenderSpatialCascade,m_StaticCasterQuery);
                    for(const auto proxy:m_StaticCasterQuery)append(cascade,proxy);
                }
                for(const auto proxy:m_ShadowCasterStore.CascadeFallbacks())
                {
                    if(m_ShadowCasterStore.CascadeSources(proxy).empty())continue;
                    const auto& caster=*m_ShadowCasterStore.FindCaster(proxy);
                    for(std::size_t cascade=0;cascade<frusta.size();++cascade)
                        if(!caster.hasBounds || frusta[cascade].Intersects(caster.bounds))append(cascade,proxy);
                }
            }
            {
                VANS_PROFILE_SCOPE("Shadow::SelectCascadeCandidates",Vans::ProfileCategory::RenderPrepare);
                for(auto& sources:m_CurrentCascadeShadowDrawPlan.cascades)std::sort(sources.begin(),sources.end());
            }
        }
        m_CurrentPunctualShadowDrawPlan=m_Scene->BuildPunctualShadowDrawPlan(m_CurrentRenderSceneSnapshot.punctualShadowJobs);
    }

	// Frame-local uploads precede swapchain acquire. Retire the owning slot
	// before writing; one configured slot therefore retires the previous frame.
	{
		VansFrameContextRingSlot& uploadSlot =
			m_FrameContextRingSlots[m_CurrentFrameContextSlotIndex % m_ConfiguredFramesInFlight];
		VANS_PROFILE_SCOPE("Vulkan::RetireSlot.BeforeFrameWrites", Vans::ProfileCategory::RenderPrepare);
		if (!WaitForFrameContextRingSlot(uploadSlot))
		{
			m_HasCurrentRenderView = false;
			return {
				VansRenderSubmissionPrepareStatus::FatalProtocolViolation,
				"Failed to retire frame slot before renderer-owned resource writes"
			};
		}
		m_ActiveFrameContextSlot = &uploadSlot;
	}
	if (!PublishReadySkyLighting())
		return {VansRenderSubmissionPrepareStatus::RecoverableFailure, "Sky lighting publication could not retire submitted readers"};
	if (m_Scene && m_CurrentRenderSceneSnapshot.sceneReady)
	{
		auto& skyFrame = m_CurrentRenderSceneSnapshot.light.skyLighting;
		skyFrame = m_Scene->GetSkyLighting().ResolveFrame(skyFrame.intensity);
	}
	// The frame context is the source of truth for the GBuffer writer and readers.
	CurrentFrameContext().gbufferTargetSlot = GetFrameResourceSlot();
	const VansFrameResourceSelection frameResources = GetCurrentFrameResourceSelection();
	if (m_ReflectionProbeUpload)
	{
		const auto result = m_ReflectionProbeUpload->Poll();
		if (result != VK_SUCCESS && result != VK_NOT_READY)
		{
			m_DeviceLost = m_DeviceLost || result == VK_ERROR_DEVICE_LOST;
			m_HasCurrentRenderView = false;
			return {VansRenderSubmissionPrepareStatus::RecoverableFailure, "Reflection upload completion query failed"};
		}
		if (!m_CurrentRenderSceneSnapshot.sceneReady && m_ReflectionProbeUpload->StagingAllocationBytes())
			m_ReflectionProbeUpload->ReleaseScratch();
	}
	if (m_Scene != nullptr && m_CurrentRenderSceneSnapshot.sceneReady)
	{
		if (!m_ReflectionProbeUpload) m_ReflectionProbeUpload = std::make_unique<VansReflectionProbePageUpload>(*this);
		// 探针驱逐按真实时间推进，Editor 与暂停 Play 会冻结场景时钟。
		const auto now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
		if (!m_Scene->GetReflectionProbeSystem()->PrepareStreamingFrame(*m_ReflectionProbeUpload, m_CurrentRenderView,
			now, frameResources.frameSlot, m_ConfiguredFramesInFlight))
		{
			m_HasCurrentRenderView = false;
			return {VansRenderSubmissionPrepareStatus::RecoverableFailure, "Reflection frame-slot publication failed"};
		}
	}

	if (m_Scene != nullptr && m_CurrentRenderSceneSnapshot.sceneReady &&
		!m_Scene->BindFrameDescriptorSetsForSlot(
			frameResources.frameSlot, frameResources.gbufferTargetSlot))
	{
		m_HasCurrentRenderView = false;
		return {
			VansRenderSubmissionPrepareStatus::RecoverableFailure,
			"Failed to bind frame descriptor sets for the selected slot"
		};
	}
	if (m_Scene != nullptr && m_CurrentRenderSceneSnapshot.sceneReady &&
		!BindFrameOpaqueDepthReaders(VansRenderPassManager::GetInstance(),
			frameResources.frameSlot, frameResources.gbufferTargetSlot))
	{
		m_HasCurrentRenderView = false;
		return {
			VansRenderSubmissionPrepareStatus::RecoverableFailure,
			"Failed to bind frame-local opaque depth readers"
		};
	}

	if (!m_CameraFrameResourcesReady ||
		(m_CurrentRenderSceneSnapshot.sceneReady &&
			!UploadRenderLightFrameData(m_CurrentRenderSceneSnapshot.light)))
	{
		m_HasCurrentRenderView = false;
		return {
			VansRenderSubmissionPrepareStatus::RecoverableFailure,
			"Renderer-owned camera/light frame resources are unavailable or rejected the frame payload"
		};
	}

	const VansRenderViewSnapshot& view = m_CurrentRenderView;
	const float width = static_cast<float>(view.viewportWidth);
	const float height = static_cast<float>(view.viewportHeight);
	// The previous matrices and jitter sequence belong to submitted frames.
	// Keep this candidate reversible until the frame submit graph succeeds.
	m_CameraDataBeforePendingFrame = m_CameraData;
	m_CameraFramePendingSubmission = true;
	m_CurrentCameraFrameIndex = m_CameraRenderFrameIndex;
	const std::uint32_t sequenceIndex = m_CurrentCameraFrameIndex & 1023u;
	float jitterPixelX = 0.0f;
	float jitterPixelY = 0.0f;
	GetTemporalUpscaleJitterOffset(
		sequenceIndex,
		jitterPixelX,
		jitterPixelY);

	m_CameraTemporalJitter = BuildVulkanTemporalJitter(
		glm::vec2(jitterPixelX, jitterPixelY),
		glm::vec2(width, height));
	const glm::mat4 jitteredProjection = m_CameraTemporalJitter.valid
		? ApplyClipSpaceJitter(view.projection, m_CameraTemporalJitter.ndcOffset)
		: view.projection;
	const glm::mat4 inverseView = glm::inverse(view.view);
	const glm::mat4 viewProjection = jitteredProjection * view.view;
	const glm::mat4 unjitteredViewProjection = view.projection * view.view;
	const bool resetHistory = view.historyReset != VansRenderViewHistoryReset::None ||
		m_CurrentCameraFrameIndex == 0;
	const bool resetSSRHistory = resetHistory ||
		m_CameraData.screenParams.x != width || m_CameraData.screenParams.y != height;

	m_CameraData.cameraPosition = glm::vec4(view.position, 1.0f);
	m_CameraData.cameraDirection = glm::vec4(view.forward, 0.0f);
	if (resetHistory)
	{
        if (m_Scene)
        {
            m_GIReceiverVisibility.state.frame = 0;
            m_SSGI.history.Invalidate();
        }
		m_CameraData.lastPreviousViewMatrix = view.view;
		m_CameraData.lastPreviousProjectionMatrix = jitteredProjection;
		m_CameraData.lastPreviousViewProjectionMatrix = viewProjection;
		m_CameraData.lastViewMatrix = view.view;
		m_CameraData.lastProjectionMatrix = jitteredProjection;
		m_CameraData.lastViewProjectionMatrix = viewProjection;
		m_CameraData.lastUnjitteredViewProjectionMatrix = unjitteredViewProjection;
	}
	else
	{
		m_CameraData.lastPreviousViewMatrix = m_CameraData.lastViewMatrix;
		m_CameraData.lastPreviousProjectionMatrix = m_CameraData.lastProjectionMatrix;
		m_CameraData.lastPreviousViewProjectionMatrix = m_CameraData.lastViewProjectionMatrix;
		m_CameraData.lastViewMatrix = m_CameraData.viewMatrix;
		m_CameraData.lastProjectionMatrix = m_CameraData.projectionMatrix;
		m_CameraData.lastViewProjectionMatrix = m_CameraData.viewProjectionMatrix;
		m_CameraData.lastUnjitteredViewProjectionMatrix =
			m_CameraData.unjitteredViewProjectionMatrix;
	}

	m_CameraData.viewMatrix = view.view;
	m_CameraData.projectionMatrix = jitteredProjection;
	m_CameraData.viewProjectionMatrix = viewProjection;
	m_CameraData.unjitteredViewProjectionMatrix = unjitteredViewProjection;
	m_TemporalReprojectionJitterUV =
		ExtractTemporalJitterUV(m_CameraData.lastViewProjectionMatrix, m_CameraData.lastUnjitteredViewProjectionMatrix) -
		ExtractTemporalJitterUV(viewProjection, unjitteredViewProjection);
	m_UnjitteredCameraProjection = view.projection;
	m_CameraData.inverseViewMatrix = inverseView;
	m_CameraData.inverseProjectionMatrix = glm::inverse(jitteredProjection);
	m_CameraData.screenParams = glm::vec4(width, height, 1.0f / width, 1.0f / height);
	m_CameraData.frameParams = glm::vec4(
		static_cast<float>(m_CurrentCameraFrameIndex),
		static_cast<float>(frame.Timing().elapsedSeconds),
		GetTemporalUpscaleMipBias(),
		resetSSRHistory ? 1.0f : 0.0f);
	m_CameraData.cameraParams = glm::vec4(
		view.nearClip,
		view.farClip,
		glm::degrees(view.fieldOfViewRadians),
		view.aspectRatio);

	if (!CurrentFrameSlot().cameraDataBuffer.SetBufferData(&m_CameraData, 0, sizeof(m_CameraData)))
	{
		return {
			VansRenderSubmissionPrepareStatus::RecoverableFailure,
			"Renderer-owned camera frame buffer upload failed"
		};
	}
	return { VansRenderSubmissionPrepareStatus::Ready, {} };
}

const VansGraphics::VansRenderTransformFrameData*
VansGraphics::VansVKDevice::FindCurrentRenderTransform(
	VansRenderProxyHandle proxy) const
{
	if (!proxy.IsValid() || proxy.index >= m_CurrentTransformKeys.size() ||
		m_CurrentTransformKeys[proxy.index] != MakeRenderProxyStableId(proxy))
	{
		return nullptr;
	}
	const std::uint32_t index = m_CurrentTransformIndices[proxy.index];
	return index < m_CurrentRenderSceneSnapshot.transforms.size()
		? &m_CurrentRenderSceneSnapshot.transforms[index]
		: nullptr;
}

VansGraphics::VansTemporalCameraSnapshot
VansGraphics::VansVKDevice::CaptureTemporalCameraSnapshot() const
{
	VansTemporalCameraSnapshot snapshot;
	snapshot.view = m_CameraData.viewMatrix;
	snapshot.projection = m_UnjitteredCameraProjection;
	snapshot.previousViewProjection = m_CameraData.lastUnjitteredViewProjectionMatrix;
	snapshot.position = glm::vec3(m_CameraData.cameraPosition);
	snapshot.up = glm::normalize(glm::vec3(m_CameraData.inverseViewMatrix[1]));
	snapshot.right = glm::normalize(glm::vec3(m_CameraData.inverseViewMatrix[0]));
	snapshot.forward = glm::normalize(glm::vec3(m_CameraData.cameraDirection));
	snapshot.jitter = m_CameraTemporalJitter;
	snapshot.frameIndex = m_CurrentCameraFrameIndex;
	snapshot.nearClip = m_CameraData.cameraParams.x;
	snapshot.farClip = m_CameraData.cameraParams.y;
	snapshot.fovRadians = glm::radians(m_CameraData.cameraParams.z);
	return snapshot;
}

bool VansGraphics::VansVKDevice::UploadLightCookies(const VansLightCookieFrame& frame)
{
    if (!m_Scene) return false;
    auto* neutral = static_cast<VansTexture*>(m_Scene->GetTextureAsset("defaultAlbedo"));
    if (!neutral) return false;
    auto data = frame.data;
    std::vector<VkDescriptorImageInfo> infos(VANS_LIGHT_COOKIE_COUNT,
        {neutral->GetImage().GetSampler(), neutral->GetImage().GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL});
    for (unsigned i = 0; i < VANS_LIGHT_COOKIE_COUNT; ++i)
    {
        if (frame.textures[i].empty() || data[i].options.x <= 0) continue;
        auto* texture = static_cast<VansTexture*>(m_Scene->GetTextureAsset(frame.textures[i]));
        const bool ready = texture && texture->m_TextureType == TEXTURE_2D &&
            texture->GetImage().GetImageView() != VK_NULL_HANDLE;
        const auto format = ready ? texture->GetImage().GetImageCreateInfo().format : VK_FORMAT_UNDEFINED;
        const bool linear = format == VK_FORMAT_R8_UNORM || format == VK_FORMAT_R8G8_UNORM ||
            format == VK_FORMAT_R8G8B8A8_UNORM || format == VK_FORMAT_R16_SFLOAT || format == VK_FORMAT_R16G16B16A16_SFLOAT ||
            format == VK_FORMAT_BC1_RGB_UNORM_BLOCK || format == VK_FORMAT_BC1_RGBA_UNORM_BLOCK ||
            format == VK_FORMAT_BC2_UNORM_BLOCK || format == VK_FORMAT_BC3_UNORM_BLOCK ||
            format == VK_FORMAT_BC4_UNORM_BLOCK || format == VK_FORMAT_BC5_UNORM_BLOCK ||
            format == VK_FORMAT_BC6H_UFLOAT_BLOCK || format == VK_FORMAT_BC7_UNORM_BLOCK;
        if (!ready || !linear || (data[i].options.y == 1 && texture->GetWidth() != 2 * texture->GetHeight()))
        {
            data[i].options.x = 0;
            if (m_InvalidLightCookies.insert(frame.textures[i]).second)
                VANS_LOG_WARN("[LightCookie] Expected a ready linear Texture2D (point: 2:1 panorama): " << frame.textures[i]);
            continue;
        }
        infos[i] = {texture->GetImage().GetSampler(), texture->GetImage().GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    }
    const auto& sets = m_Scene->GetGlobalDescriptorSets();
    bool changed = sets != m_LightCookieDescriptorSets || infos.size() != m_LightCookieDescriptors.size();
    if (!changed) for (size_t i = 0; i < infos.size(); ++i)
        changed |= infos[i].imageView != m_LightCookieDescriptors[i].imageView || infos[i].sampler != m_LightCookieDescriptors[i].sampler;
    if (changed)
    {
        // 只有资源切换才等待在途提交；逐帧姿态/强度不会改写描述符。
        if (!WaitForDevice()) return false;
        auto* manager = VansVKDescriptorManager::GetInstance();
        manager->BeginDescriptorUpdate();
        for (VkDescriptorSet set : sets)
            manager->WriteImageDescriptor(set, GLOBAL_BINDING_LIGHT_COOKIE_TEXTURES,
                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, infos);
        manager->CommitDescriptorUpdates();
        for (size_t i = 0; i < infos.size(); ++i)
            if (i >= m_LightCookieDescriptors.size() ||
                infos[i].imageView != m_LightCookieDescriptors[i].imageView ||
                infos[i].sampler != m_LightCookieDescriptors[i].sampler)
                m_GILightingContentChanges.AddCookie(i, 1.0f);
        m_LightCookieDescriptors = std::move(infos);
        m_LightCookieDescriptorSets = sets;
    }
    return CurrentFrameSlot().lightCookieDataBuffer.SetBufferData(data.data(), 0, sizeof(data));
}
