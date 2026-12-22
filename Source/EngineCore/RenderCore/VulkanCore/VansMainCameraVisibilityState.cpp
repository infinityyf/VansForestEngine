#include "VansMainCameraVisibilityState.h"

#include "../VansRenderFrame.h"
#include "../VansDrawSubmission.h"
#include "../VansShaderManager.h"
#include "VansDescriptorSetLayouts.h"
#include "VansVKDevice.h"
#include "VansVKDescriptorManager.h"
#include "VansFrameSubmitOrchestrator.h"
#include "../../RuntimeCore/VansFramePhase.h"
#include "../../Util/VansLog.h"
#include "../../Util/VansProfiler.h"

#include <algorithm>
#include <cmath>
#include "../VansRenderDiagnostics.h"
#include <cstring>
#include <utility>

namespace
{
	bool NearlyEqual(float a, float b, float epsilon)
	{
		return std::abs(a - b) <= epsilon;
	}
}

VansGraphics::VansMainCameraVisibilityState::FrameSlot&
VansGraphics::VansMainCameraVisibilityState::ActiveSlot()
{
	return m_FrameSlots[m_ActiveFrameSlotIndex];
}

const VansGraphics::VansMainCameraVisibilityState::FrameSlot&
VansGraphics::VansMainCameraVisibilityState::ActiveSlot() const
{
	return m_FrameSlots[m_ActiveFrameSlotIndex];
}

void VansGraphics::VansMainCameraVisibilityState::ReleaseSlotGpuResources(
	FrameSlot& slot,
	VkDevice device)
{
	if (slot.cullObjectBuffer.GetNativeBuffer() != VK_NULL_HANDLE)
		slot.cullObjectBuffer.DestroyVulkanBuffer(device);
	if (slot.visibilityBuffer.GetNativeBuffer() != VK_NULL_HANDLE)
		slot.visibilityBuffer.DestroyVulkanBuffer(device);
	slot.bufferCapacity = 0;
	slot.pendingVisibilityReadback = false;
	slot.recordedFramePendingSubmission = false;
}

bool VansGraphics::VansMainCameraVisibilityState::EnsureActiveGpuResources(
	VansVKDevice& device,
	uint32_t candidateCount)
{
	if (candidateCount == 0)
		return true;

	FrameSlot& slot = ActiveSlot();
	if (candidateCount <= slot.bufferCapacity &&
		slot.cullObjectBuffer.GetNativeBuffer() != VK_NULL_HANDLE &&
		slot.visibilityBuffer.GetNativeBuffer() != VK_NULL_HANDLE)
	{
		return true;
	}

	const uint32_t newCapacity = std::max(candidateCount, std::max(128u, slot.bufferCapacity * 2u));
	VkDevice nativeDevice = device.GetLogicDevice();
	ReleaseSlotGpuResources(slot, nativeDevice);

	const VkDeviceSize objectBytes = sizeof(VansMainCameraCullObjectGPU) * static_cast<VkDeviceSize>(newCapacity);
	const VkDeviceSize visibilityBytes = sizeof(uint32_t) * static_cast<VkDeviceSize>(newCapacity);
	const bool objectOk = slot.cullObjectBuffer.CreatVulkanBuffer(
		nativeDevice,
		objectBytes,
		VK_FORMAT_R32_SFLOAT,
		VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
		VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
	const char* randomReadSetting=VansGraphics::RenderDiagnosticOption("FORESTENGINE_MAIN_CAMERA_VISIBILITY_RANDOM_READ");
	const bool hasRandomReadSetting=randomReadSetting && randomReadSetting[0]!='\0';
	const bool requestRandomRead=!hasRandomReadSetting || std::strcmp(randomReadSetting,"1")==0;
	if (hasRandomReadSetting && !requestRandomRead && std::strcmp(randomReadSetting,"0")!=0)
		VANS_LOG_ERROR("[MainCameraHiZCull] Invalid FORESTENGINE_MAIN_CAMERA_VISIBILITY_RANDOM_READ; using original upload policy.");
	const auto createVisibility=[&](bool randomRead)
	{
		// 只切换本 SSBO 的既有策略选择。HOST_CACHED 在 GpuToCpu 路径是 VMA 偏好，非平台硬性要求。
		const VkMemoryPropertyFlags properties=VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
			(randomRead ? VK_MEMORY_PROPERTY_HOST_CACHED_BIT : 0u);
		return slot.visibilityBuffer.CreatVulkanBuffer(nativeDevice,visibilityBytes,VK_FORMAT_R32_UINT,
			VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,properties) && slot.visibilityBuffer.PersistentMap();
	};
	bool visibilityOk=createVisibility(requestRandomRead);
	bool allocationFallback=false;
	if (!visibilityOk && requestRandomRead)
	{
		VANS_LOG("[MainCameraHiZCull] Random-read allocation/mapping failed; retrying original upload policy.");
		slot.visibilityBuffer.DestroyVulkanBuffer(nativeDevice);
		allocationFallback=true;
		visibilityOk=createVisibility(false);
	}
	if (!objectOk || !visibilityOk)
	{
		ReleaseSlotGpuResources(slot, nativeDevice);
		VANS_LOG_ERROR("[MainCameraHiZCull] Failed to create cull buffers.");
		return false;
	}

	uint32_t memoryTypeIndex=UINT32_MAX;
	VkMemoryPropertyFlags memoryProperties=0;
	const bool memoryPropertiesAvailable=slot.visibilityBuffer.GetAllocationMemoryProperties(memoryTypeIndex,memoryProperties);
	VANS_LOG("[MainCameraHiZCull] Visibility memory: slot="<<m_ActiveFrameSlotIndex
		<<" bytes="<<visibilityBytes<<" requested="<<(requestRandomRead ? "random-read" : "persistent-upload")
		<<" effective="<<(requestRandomRead && !allocationFallback ? "random-read" : "persistent-upload")
		<<" allocationFallback="<<allocationFallback<<" propertiesAvailable="<<memoryPropertiesAvailable
		<<" memoryType="<<memoryTypeIndex<<" propertyFlags="<<memoryProperties
		<<" hostVisible="<<bool(memoryProperties&VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)
		<<" hostCached="<<bool(memoryProperties&VK_MEMORY_PROPERTY_HOST_CACHED_BIT)
		<<" hostCoherent="<<bool(memoryProperties&VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)
		<<" deviceLocal="<<bool(memoryProperties&VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)
		<<" cachePreferenceFallback="<<(requestRandomRead && !allocationFallback &&
			!(memoryProperties&VK_MEMORY_PROPERTY_HOST_CACHED_BIT)));
	slot.bufferCapacity = newCapacity;
	return true;
}

bool VansGraphics::VansMainCameraVisibilityState::ConsumeActiveReadback(const VansRenderViewSnapshot& view)
{
	VANS_PROFILE_SCOPE("Visibility::MainCamera.ConsumeActiveReadback", Vans::ProfileCategory::RenderPrepare);
	FrameSlot& slot = ActiveSlot();
	if (!slot.pendingVisibilityReadback)
		return false;
	if (slot.visibilityBuffer.GetNativeBuffer() == VK_NULL_HANDLE ||
		!slot.visibilityBuffer.IsMapped())
	{
		slot.pendingVisibilityReadback = false;
		return false;
	}

	const uint32_t count = std::min(
		static_cast<uint32_t>(slot.dispatchedNodeIds.size()),
		slot.bufferCapacity);
	if (count == 0)
	{
		slot.pendingVisibilityReadback = false;
		return false;
	}
	if (slot.dispatchedFrameSerial <= m_LastConsumedFrameSerial)
	{
		slot.pendingVisibilityReadback = false;
		return false;
	}
	if (!IsCameraMotionCompatible(view, slot.dispatchedSourcePose))
	{
		slot.pendingVisibilityReadback = false;
		m_LastConsumedFrameSerial = slot.dispatchedFrameSerial;
		ClearRetiredResult();
		return true;
	}

	{
		VANS_PROFILE_SCOPE("Visibility::MainCamera.ReadbackInvalidate", Vans::ProfileCategory::RenderPrepare);
		slot.visibilityBuffer.InvalidateMappedRange(0, sizeof(uint32_t) * count);
	}
	const auto* visibility = static_cast<const uint32_t*>(slot.visibilityBuffer.GetMappedPtr());
	uint32_t culledCount = 0;
	size_t debugCount = 0;
	{
		VANS_PROFILE_SCOPE("Visibility::MainCamera.ReadbackReset", Vans::ProfileCategory::RenderPrepare);
		m_DrawVisibilityByProxy.Clear();
		m_DrawVisibilityByProxy.Reserve(count);
	}
	{
		VANS_PROFILE_SCOPE("Visibility::MainCamera.ReadbackDecode", Vans::ProfileCategory::RenderPrepare);
		for (uint32_t index = 0; index < count; ++index)
		{
			const bool visible = visibility[index] != 0;
			const uint64_t nodeId = slot.dispatchedNodeIds[index];
			const VansRenderProxyHandle proxy{static_cast<std::uint32_t>(nodeId),
				static_cast<std::uint32_t>(nodeId >> 32u)};
			*m_DrawVisibilityByProxy.TryEmplace(proxy).first = {visible,index};
			if (!visible)
			{
				++culledCount;
				if (slot.captureDebugCandidates)
				{
					if (debugCount == m_PendingCulledDebugNodes.size())
						m_PendingCulledDebugNodes.emplace_back();
					m_PendingCulledDebugNodes[debugCount++] = slot.debugCandidates[index];
				}
			}
		}
	}
	m_PendingCulledDebugNodes.resize(debugCount);
	m_Stats.hizCulledCount = culledCount;
	m_Stats.periodicRefreshResult = slot.periodicRefresh;
	m_LastConsumedFrameSerial = slot.dispatchedFrameSerial;
	m_RetiredSourcePose = slot.dispatchedSourcePose;
    m_GpuResultCount=count;
    if(m_GpuDrawEnabled)
    {
        m_GpuReadbackSource=slot.visibilityBuffer.GetNativeBuffer();
        m_GpuReadbackLease=slot.visibilityBuffer.RetainNativeResources();
        m_GpuReadbackSerial=slot.dispatchedFrameSerial;
    }

	slot.pendingVisibilityReadback = false;
	return true;
}

bool VansGraphics::VansMainCameraVisibilityState::IsCameraMotionCompatible(
	const VansRenderViewSnapshot& view, const HiZSourcePose& source) const
{
	const glm::vec3 displacement = view.position - source.position;
	const float distance = m_Settings.cameraMotionDisableDistance;
	const float alignment = std::clamp(glm::dot(view.forward, source.forward), -1.0f, 1.0f);
	return glm::dot(displacement, displacement) <= distance * distance &&
		std::acos(alignment) <= m_Settings.cameraMotionDisableAngleRadians;
}

bool VansGraphics::VansMainCameraVisibilityState::UpdateHistory(
	const VansRenderViewSnapshot& viewSnapshot, bool occlusionPolicyChanged)
{
	VANS_PROFILE_SCOPE("Visibility::MainCamera.UpdateHistory", Vans::ProfileCategory::RenderPrepare);
	const glm::uvec2 extent{ viewSnapshot.viewportWidth, viewSnapshot.viewportHeight };

	bool invalidate = occlusionPolicyChanged || !m_History.hasValidHistory ||
		viewSnapshot.historyReset != VansRenderViewHistoryReset::None;
	if (m_History.hasValidHistory)
	{
		invalidate |= !IsCameraMotionCompatible(viewSnapshot,
			{m_History.previousCameraPosition, m_History.previousCameraForward});
		invalidate |= extent.x != m_History.previousExtent.x ||
			extent.y != m_History.previousExtent.y;
		invalidate |= !NearlyEqual(
			viewSnapshot.fieldOfViewRadians,
			m_History.previousFov,
			glm::radians(0.5f));
		invalidate |= !NearlyEqual(
			viewSnapshot.nearClip,
			m_History.previousNearClip,
			0.001f);
		invalidate |= !NearlyEqual(
			viewSnapshot.farClip,
			m_History.previousFarClip,
			5.0f);
	}

	if (invalidate)
	{
		m_History.invalidFrames = std::max(m_History.invalidFrames, 2u);
		InvalidateHiZResults();
	}
	else if (m_History.invalidFrames > 0)
	{
		--m_History.invalidFrames;
	}

	m_History.previousCameraPosition = viewSnapshot.position;
	m_History.previousCameraForward = viewSnapshot.forward;
	m_History.previousExtent = extent;
	m_History.previousFov = viewSnapshot.fieldOfViewRadians;
	m_History.previousNearClip = viewSnapshot.nearClip;
	m_History.previousFarClip = viewSnapshot.farClip;
	m_History.hasValidHistory = true;
	m_Stats.historyValid = m_History.invalidFrames == 0;
	return invalidate;
}

void VansGraphics::VansMainCameraVisibilityState::ClearRetiredResult()
{
	m_DrawVisibilityByProxy.Clear();
	ClearGpuDrawSource();
	m_PendingCulledDebugNodes.clear();
	m_Stats.hizCulledCount = 0;
	m_Stats.periodicRefreshResult = false;
}

void VansGraphics::VansMainCameraVisibilityState::InvalidateHiZResults()
{
	ClearRetiredResult();
	// Pending results from both slots still describe the previous view.
	for (FrameSlot& slot : m_FrameSlots)
	{
		slot.pendingVisibilityReadback = false;
		slot.recordedFramePendingSubmission = false;
	}
}

bool VansGraphics::VansMainCameraVisibilityState::ShouldCullClassRunHiZ(
	VansMainCameraCullClass cullClass) const
{
	const VansMainCameraHiZCullSettings& s = m_Settings;
	if (!s.enabled)
		return false;
	switch (cullClass)
	{
	case VansMainCameraCullClass::Opaque:
		return s.enableOpaque;
	case VansMainCameraCullClass::Hair:
		return s.enableHair;
	case VansMainCameraCullClass::Transparent:
		return s.enableTransparent;
	case VansMainCameraCullClass::ForwardOpaquePreAtmosphere:
		return s.enableForwardOpaquePreAtmosphere;
	case VansMainCameraCullClass::Decal:
		return s.enableDecal;
	default:
		return false;
	}
}

void VansGraphics::VansMainCameraVisibilityState::AppendCandidate(
	FrameSlot& slot,
	const VansRenderMainCameraCullInput& input,
	const VansRenderClipFrustum& frustum,
	const VansRenderSceneFrameSnapshot& sceneSnapshot,
	const VansRenderWorld& renderWorld)
{
	const auto proxy = input.proxy;
	if (proxy.index >= m_CurrentCullBySlot.size())
		m_CurrentCullBySlot.resize(std::size_t(proxy.index) + 1);
	auto& current = m_CurrentCullBySlot[proxy.index];
	const bool staticVisible = current.generation == proxy.generation &&
		current.visibilityGeneration==m_CurrentCullGeneration && current.frustumVisible;
	if(current.generation!=proxy.generation || current.visibilityGeneration!=m_CurrentCullGeneration)
		current=CurrentCullRecord{};
	current.generation = proxy.generation;
	current.visibilityGeneration=m_CurrentCullGeneration;
	const bool retained = input.detailIndex == VansRenderMainCameraCullInput::Retained;
	if (retained && !staticVisible)
	{
		current.frustumVisible = false;
		return;
	}
	const auto detail = sceneSnapshot.ResolveMainCameraCullData(input, renderWorld);
	if (!detail.bounds)
	{
		current.frustumVisible = true;
		++m_Stats.forcedVisibleCount;
		return;
	}

	const auto& bounds = *detail.bounds;
	current.frustumVisible = retained || frustum.IntersectsOBB(bounds.obb);
	if (!current.frustumVisible)
		return;

	++m_Stats.frustumVisibleCount;
	if (!ShouldCullClassRunHiZ(input.cullClass))
		return;

	const uint64_t nodeId = MakeRenderProxyStableId(proxy);
	uint32_t flags = 0;
	if (input.cullClass == VansMainCameraCullClass::Transparent)
		flags |= VANS_MAIN_CAMERA_CULL_TRANSPARENT;

	auto [entry, inserted] = m_CullHistoryByProxy.TryEmplace(proxy);
	auto& history = *entry;
	const bool checkBounds = detail.boundsRevision == 0 || detail.boundsRevision != history.boundsRevision;
	if (inserted || history.lastCandidateFrame != m_FrameIndex - 1u ||
		(checkBounds && RenderOBBChanged(bounds.obb, history.bounds, 1.0e-3f)))
	{
		history.bounds = bounds.obb;
		history.forcedFrames = std::max(m_Settings.forceVisibleFramesAfterChange, 1u);
		history.firstCompatibleSerial = m_CurrentFrameSerial;
	}
	history.boundsRevision = detail.boundsRevision;
	history.lastCandidateFrame = m_FrameIndex;

	if (history.forcedFrames > 0)
	{
		flags |= VANS_MAIN_CAMERA_CULL_FORCE_VISIBLE;
		--history.forcedFrames;
		++m_Stats.forcedVisibleCount;
	}

	if (m_History.invalidFrames > 0)
		flags |= VANS_MAIN_CAMERA_CULL_FORCE_VISIBLE;

	if (slot.periodicRefresh || m_Settings.refreshCulledEveryNFrames <= 1u)
		flags |= VANS_MAIN_CAMERA_CULL_FORCE_VISIBLE;

	const auto candidateIndex = static_cast<uint32_t>(slot.gpuObjects.size());
	if (slot.captureDebugCandidates)
	{
		if (candidateIndex == slot.debugCandidates.size())
			slot.debugCandidates.emplace_back();
		auto& candidate = slot.debugCandidates[candidateIndex];
		candidate.nodeId = nodeId;
		candidate.nodeName = detail.nodeName;
		candidate.cullClass = input.cullClass;
		candidate.bounds = bounds;
	}

	VansMainCameraCullObjectGPU gpuObject;
	gpuObject.center = glm::vec4(bounds.obb.center, 1.0f);
	gpuObject.axisXHalf = glm::vec4(bounds.obb.axisX * bounds.obb.halfExtent.x, 0.0f);
	gpuObject.axisYHalf = glm::vec4(bounds.obb.axisY * bounds.obb.halfExtent.y, 0.0f);
	gpuObject.axisZHalf = glm::vec4(bounds.obb.axisZ * bounds.obb.halfExtent.z, 0.0f);
	gpuObject.nodeIndex = candidateIndex;
	gpuObject.flags = flags;

	current.hasHiZCandidate = true;
	// The retired bit is usable only for a continuous candidate with the same bounds.
	if (m_LastConsumedFrameSerial >= history.firstCompatibleSerial)
	{
		if (const auto* retired = m_DrawVisibilityByProxy.Find(proxy))
			current.hiZ = *retired;
	}
	slot.gpuObjects.push_back(gpuObject);
	slot.dispatchedNodeIds.push_back(nodeId);
}

void VansGraphics::VansMainCameraVisibilityState::RefreshPublishedSources(const VansRenderSceneFrameSnapshot& snapshot)
{
    const auto& inputs=snapshot.mainCameraCull.Inputs();
    if(m_SourceSceneEpoch!=snapshot.sceneEpoch || m_PreviousCullInputs.size()!=inputs.size())
    {
        m_RetainedSourceLocations.Clear(); m_DetailedSourceIndices.clear(); m_PreviousCullInputs.clear();
        m_SourceSceneEpoch=snapshot.sceneEpoch;
    }
    inputs.ForEachChangedPage(m_PreviousCullInputs,[&](std::size_t first,const auto* values,std::size_t count) {
        for(std::size_t offset=0;offset<count;++offset)
        {
            const auto index=first+offset;
            if(index>=m_PreviousCullInputs.size())continue;
            const auto& old=m_PreviousCullInputs[index];
            if(old.detailIndex==VansRenderMainCameraCullInput::Retained)
            {
                if(auto* found=m_RetainedSourceLocations.Find(old.proxy))
                {
                    auto& locations=found->inputs;
                    locations.erase(std::remove(locations.begin(),locations.end(),index),locations.end());
                    if(locations.empty())m_RetainedSourceLocations.Erase(old.proxy);
                }
            }
            else
            {
                const auto found=std::lower_bound(m_DetailedSourceIndices.begin(),m_DetailedSourceIndices.end(),index);
                if(found!=m_DetailedSourceIndices.end() && *found==index)m_DetailedSourceIndices.erase(found);
            }
        }
        for(std::size_t offset=0;offset<count;++offset)
        {
            const auto index=first+offset;
            const auto& input=values[offset];
            if(input.detailIndex==VansRenderMainCameraCullInput::Retained)
            {
                auto& locations=m_RetainedSourceLocations.TryEmplace(input.proxy).first->inputs;
                locations.insert(std::lower_bound(locations.begin(),locations.end(),index),index);
            }
            else m_DetailedSourceIndices.insert(std::lower_bound(m_DetailedSourceIndices.begin(),m_DetailedSourceIndices.end(),index),index);
        }
    });
    m_PreviousCullInputs=inputs;
}

void VansGraphics::VansMainCameraVisibilityState::PrepareFrame(
	const VansRenderViewSnapshot& view,
	const VansRenderSceneFrameSnapshot& sceneSnapshot,
	VansRenderWorld& renderWorld,
	uint32_t frameSlotIndex,
	uint64_t frameSerial)
{
	VANS_ASSERT_FRAME_PHASE(VansFramePhase::RenderThreadConsume);
	m_ActiveFrameSlotIndex = frameSlotIndex % kFrameSlotCount;
	m_CurrentFrameSerial = frameSerial;
	m_PreparedGpuDrawStatistics = 0;
	m_PreparedGpuDrawSerial = 0;
	++m_CurrentCullGeneration;
	FrameSlot& slot = ActiveSlot();
    // The existing slot fence has retired before PrepareFrame. Other slots keep
    // their own read leases; a carry-over cache must not be overwritten in place.
    slot.drawReadLease.reset();slot.drawSourceLease.reset();slot.drawLeasedReadBuffer=VK_NULL_HANDLE;
    slot.drawSnapshotRead=slot.drawSnapshotSource=VK_NULL_HANDLE;
    slot.drawSnapshotCount=0;slot.drawSnapshotSerial=0;slot.drawSnapshotProducerCommand=VK_NULL_HANDLE;slot.drawSnapshotRecorded=false;

	m_Stats.candidateCount = 0;
	m_Stats.frustumVisibleCount = 0;
	m_Stats.forcedVisibleCount = 0;
	const bool hiZWasEnabled = m_Stats.enabled;
	const auto& nextSettings = sceneSnapshot.mainCameraHiZCullSettings;
	const bool occlusionPolicyChanged = m_Settings.depthBiasMeters != nextSettings.depthBiasMeters ||
		m_Settings.maxScreenCoverageForCull != nextSettings.maxScreenCoverageForCull ||
		(m_Settings.refreshCulledEveryNFrames <= 1u) != (nextSettings.refreshCulledEveryNFrames <= 1u);
	m_Settings = nextSettings;
	m_Stats.enabled = sceneSnapshot.sceneReady && m_Settings.enabled;
	m_DrawCallStatsFrameSerial.store(frameSerial, std::memory_order_release);
	m_DrawCallStatsPacked.store(0, std::memory_order_relaxed);

	if (!sceneSnapshot.sceneReady)
	{
		slot.gpuObjects.clear();
		slot.debugCandidates.clear();
		m_CurrentCullBySlot.clear();
		InvalidateHiZResults();
		m_CullHistoryByProxy.Clear();
		m_History = VansMainCameraHiZHistoryState{};
		m_Stats.historyValid = false;
		PublishDebugSnapshot(true);
		return;
	}

    RefreshPublishedSources(sceneSnapshot);
	bool publishCulledNodes = false;
	if (m_Stats.enabled)
	{
		const bool historyInvalidated = UpdateHistory(view, occlusionPolicyChanged);
		// 先按退役帧槽原先的采集状态解码，再为本帧设置采集状态。
		const bool readbackConsumed = ConsumeActiveReadback(view);
		const bool retiredResultExpired = !readbackConsumed && !m_DrawVisibilityByProxy.Empty() &&
			!IsCameraMotionCompatible(view, m_RetiredSourcePose);
		if (retiredResultExpired)
			ClearRetiredResult();
		publishCulledNodes = historyInvalidated || readbackConsumed || retiredResultExpired;
		// 调试请求覆盖整个在途帧槽环，允许读取端跨帧获取结果。
		if (m_DebugCaptureRequested.exchange(false, std::memory_order_relaxed))
			m_DebugCaptureFrames = kFrameSlotCount;
		slot.captureDebugCandidates = m_DebugCaptureFrames > 0;
		if (slot.captureDebugCandidates)
			--m_DebugCaptureFrames;
	}
	else
	{
		slot.captureDebugCandidates = false;
		if (hiZWasEnabled)
		{
			InvalidateHiZResults();
			m_CullHistoryByProxy.Clear();
			m_History = VansMainCameraHiZHistoryState{};
			m_Stats.historyValid = false;
			m_DebugCaptureFrames = 0;
			publishCulledNodes = true;
		}
	}
	if (!slot.captureDebugCandidates)
		slot.debugCandidates.clear();
	{
		VANS_PROFILE_SCOPE("Visibility::MainCamera.ResetCandidates", Vans::ProfileCategory::RenderPrepare);
		slot.gpuObjects.clear();
		slot.dispatchedNodeIds.clear();
	}
	const uint32_t refreshEvery = std::max(m_Settings.refreshCulledEveryNFrames, 1u);
	slot.periodicRefresh = m_Stats.enabled && refreshEvery > 1u && (m_FrameIndex % refreshEvery) == 0;

	// 视锥使用当前视图，关闭历史遮挡时仍保留当前帧的视锥结果。
	const glm::mat4 viewProjection = view.projection * view.view;
	const VansRenderClipFrustum frustum(viewProjection);
	renderWorld.QueryStaticBounds(frustum, VansRenderSpatialCamera, m_StaticVisibilityQuery);
    m_ActiveSourceIndices=m_DetailedSourceIndices;
	for (const auto proxy : m_StaticVisibilityQuery)
	{
		if (proxy.index >= m_CurrentCullBySlot.size())
			m_CurrentCullBySlot.resize(std::size_t(proxy.index) + 1);
		auto& current=m_CurrentCullBySlot[proxy.index];
		if(current.generation!=proxy.generation || current.visibilityGeneration!=m_CurrentCullGeneration)
			current=CurrentCullRecord{};
		current.generation=proxy.generation;current.visibilityGeneration=m_CurrentCullGeneration;
        if(const auto* sources=m_RetainedSourceLocations.Find(proxy))
            m_ActiveSourceIndices.insert(m_ActiveSourceIndices.end(),sources->inputs.begin(),sources->inputs.end());
	}
    std::sort(m_ActiveSourceIndices.begin(),m_ActiveSourceIndices.end());
	{
		VANS_PROFILE_SCOPE("Visibility::MainCamera.CandidateLoop", Vans::ProfileCategory::RenderPrepare);
        for(const auto index:m_ActiveSourceIndices)
            AppendCandidate(slot,sceneSnapshot.mainCameraCull.Inputs()[index],frustum,sceneSnapshot,renderWorld);
	}

	if (slot.captureDebugCandidates)
		slot.debugCandidates.resize(slot.gpuObjects.size());
	m_Stats.candidateCount = static_cast<uint32_t>(slot.gpuObjects.size());
	if (m_Stats.enabled)
		++m_FrameIndex;
	PublishDebugSnapshot(publishCulledNodes);
}

bool VansGraphics::VansMainCameraVisibilityState::UploadActiveCandidates(VansVKDevice& device)
{
	VANS_ASSERT_FRAME_PHASE(VansFramePhase::GPURecord);
	FrameSlot& slot = ActiveSlot();
	const uint32_t count = static_cast<uint32_t>(slot.gpuObjects.size());
	if (count == 0)
		return true;
	if (!EnsureActiveGpuResources(device, count))
		return false;
	const VkDeviceSize objectBytes = sizeof(VansMainCameraCullObjectGPU) * static_cast<VkDeviceSize>(count);
	const VkDeviceSize visibilityBytes = sizeof(uint32_t) * static_cast<VkDeviceSize>(count);
	if (!slot.cullObjectBuffer.SetBufferData(slot.gpuObjects.data(), 0, objectBytes))
		return false;
    // GPU-driven readers first copy the retired bits. A host memset here would
    // overwrite those bits before that GPU copy executes.
    if(!m_GpuDrawEnabled)
    {
        std::vector<uint32_t> visible(count,1u);
        if(!slot.visibilityBuffer.SetBufferData(visible.data(),0,visibilityBytes))return false;
    }
	return true;
}

bool VansGraphics::VansMainCameraVisibilityState::HasActiveCandidates() const
{
	return !ActiveSlot().gpuObjects.empty();
}

bool VansGraphics::VansMainCameraVisibilityState::HasRecordedActiveCull() const
{return ActiveSlot().recordedFramePendingSubmission;}

uint32_t VansGraphics::VansMainCameraVisibilityState::GetActiveCandidateCount() const
{
	return static_cast<uint32_t>(ActiveSlot().gpuObjects.size());
}

VansGraphics::VansVKBuffer&
VansGraphics::VansMainCameraVisibilityState::GetActiveCullObjectBuffer()
{
	return ActiveSlot().cullObjectBuffer;
}

VansGraphics::VansVKBuffer&
VansGraphics::VansMainCameraVisibilityState::GetActiveVisibilityBuffer()
{
	return ActiveSlot().visibilityBuffer;
}

const VansGraphics::VansMainCameraVisibilityState::CurrentCullRecord*
VansGraphics::VansMainCameraVisibilityState::FindCurrentCull(VansRenderProxyHandle proxy) const
{
	if (proxy.index >= m_CurrentCullBySlot.size())
		return nullptr;
	const auto& record = m_CurrentCullBySlot[proxy.index];
	return record.generation == proxy.generation && record.visibilityGeneration==m_CurrentCullGeneration ? &record : nullptr;
}

bool VansGraphics::VansMainCameraVisibilityState::ShouldDraw(VansRenderProxyHandle proxy)
{
	const auto decision = EvaluateDraw(proxy);
	if (decision.statistics != 0)
		m_DrawCallStatsPacked.fetch_add(decision.statistics, std::memory_order_relaxed);
	return decision.visible;
}

void VansGraphics::VansMainCameraVisibilityState::InitializeHiZCullPass()
{
	if (m_HiZCullShader)
		return;
	m_HiZCullShader = VansShaderManager::Get().FindComputeShader("MainCameraHiZCull");
	if (!m_HiZCullShader)
		return;
	VansDescriptorSetLayoutFactory::CreateAndAllocate_MainCameraHiZCull(m_HiZCullLayout, m_HiZCullSets, kFrameSlotCount);
	if (m_HiZCullSets.size() != kFrameSlotCount)
		ReleaseHiZCullPassAtIdle();
}

void VansGraphics::VansMainCameraVisibilityState::ReleaseHiZCullPassAtIdle()
{
	auto* descriptors = VansVKDescriptorManager::GetInstance();
	descriptors->DestroyDescriptorSet(m_HiZCullSets);
	descriptors->ReleaseDescriptorSetLayout(m_HiZCullLayout);
	m_HiZCullShader = nullptr;
}

void VansGraphics::VansMainCameraVisibilityState::RecordHiZCull(VansVKDevice& device, VansVKCommandBuffer& commands,
	VansVKImage* hzb, uint32_t mipCount, VkDescriptorSetLayout globalLayout, VkDescriptorSet globalSet,
	uint32_t frameIndex, const glm::mat4& depthSourceView)
{
	// Freeze the retired result before Upload can resize it and before the new GPU clear.
	RecordGpuDrawSnapshot(device, commands);
	if (!m_HiZCullShader || !hzb || !HasActiveCandidates() || !UploadActiveCandidates(device))
		return;

	const auto set = m_HiZCullSets[m_ActiveFrameSlotIndex];
	const auto& slot = ActiveSlot();
	auto* descriptors = VansVKDescriptorManager::GetInstance();
	descriptors->BeginDescriptorUpdate();
	descriptors->WriteBufferDescriptor(set, MAIN_CAMERA_HIZ_CULL_BINDING_OBJECTS,
		VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
		{{ slot.cullObjectBuffer.GetNativeBuffer(), 0, slot.cullObjectBuffer.GetBufferSize() }});
	descriptors->WriteBufferDescriptor(set, MAIN_CAMERA_HIZ_CULL_BINDING_VISIBILITY,
		VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
		{{ slot.visibilityBuffer.GetNativeBuffer(), 0, slot.visibilityBuffer.GetBufferSize() }});
	descriptors->WriteImageDescriptor(set, MAIN_CAMERA_HIZ_CULL_BINDING_HIZ,
		VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		{{ hzb->GetSampler(), hzb->GetImageView(), VK_IMAGE_LAYOUT_GENERAL }});
	descriptors->CommitDescriptorUpdates();
	InitializeActiveVisibilityGpu(commands);

	VkMemoryBarrier hostToCompute{ VK_STRUCTURE_TYPE_MEMORY_BARRIER };
	hostToCompute.srcAccessMask = VK_ACCESS_HOST_WRITE_BIT;
	hostToCompute.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
	commands.PipelineBarrier(VK_PIPELINE_STAGE_HOST_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, { hostToCompute });

	VansMainCameraHiZCullPushConstants pc{};
	pc.objectCount = GetActiveCandidateCount();
	pc.hizMipCount = mipCount;
	pc.hizEnabled = 1;
	pc.frameIndex = frameIndex;
	pc.depthBiasMeters = m_Settings.depthBiasMeters;
	pc.maxScreenCoverageForCull = m_Settings.maxScreenCoverageForCull;
	const uint32_t groups = (pc.objectCount + 63u) / 64u;
	commands.EnsureComputeShader(*m_HiZCullShader, { globalLayout, m_HiZCullLayout });
	commands.DispatchCompute(*m_HiZCullShader, groups, 1, 1, { globalSet, set }, &pc, sizeof(pc));

	VkMemoryBarrier computeToHost{ VK_STRUCTURE_TYPE_MEMORY_BARRIER };
	computeToHost.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
	computeToHost.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
	commands.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, { computeToHost });
	MarkDispatched(depthSourceView);
}

void VansGraphics::VansMainCameraVisibilityState::MarkDispatched(const glm::mat4& depthSourceView)
{
	FrameSlot& slot = ActiveSlot();
	// Candidate preparation emitted the dense IDs in dispatch order.
	slot.dispatchedFrameSerial = m_CurrentFrameSerial;
	// Match the previous, successfully submitted camera bound to the Hi-Z shader.
	const glm::mat3 worldFromView = glm::transpose(glm::mat3(depthSourceView));
	slot.dispatchedSourcePose = {
		-(worldFromView * glm::vec3(depthSourceView[3])),
		-worldFromView[2]
	};
	slot.pendingVisibilityReadback = !slot.dispatchedNodeIds.empty();
	slot.recordedFramePendingSubmission = slot.pendingVisibilityReadback;
}

void VansGraphics::VansMainCameraVisibilityState::ResolveRecordedFrameSubmission(bool submitted)
{
	FrameSlot& slot = ActiveSlot();
    ResolveGpuDrawSnapshot(submitted);
	if (!slot.recordedFramePendingSubmission)
		return;
	slot.recordedFramePendingSubmission = false;
	if (!submitted)
	{
		slot.pendingVisibilityReadback = false;
		slot.dispatchedNodeIds.clear();
		slot.dispatchedFrameSerial = 0;
	}
}

void VansGraphics::VansMainCameraVisibilityState::PublishDebugSnapshot(bool publishCulledNodes)
{
	VANS_PROFILE_SCOPE("Visibility::MainCamera.PublishDebugSnapshot", Vans::ProfileCategory::RenderPrepare);
	std::lock_guard<std::mutex> lock(m_DebugMutex);
	m_PublishedDebugSnapshot.stats = m_Stats;
	if (publishCulledNodes)
		m_PublishedDebugSnapshot.culledNodes.swap(m_PendingCulledDebugNodes);
	m_PublishedDebugFrameSerial = m_CurrentFrameSerial;
}

VansGraphics::VansMainCameraVisibilityDebugSnapshot
VansGraphics::VansMainCameraVisibilityState::GetDebugSnapshot(bool includeCulledNodes) const
{
	if (includeCulledNodes)
		m_DebugCaptureRequested.store(true, std::memory_order_relaxed);
	VansMainCameraVisibilityDebugSnapshot snapshot;
	uint64_t publishedFrameSerial = 0;
	{
		std::lock_guard<std::mutex> lock(m_DebugMutex);
		snapshot.stats = m_PublishedDebugSnapshot.stats;
		if (includeCulledNodes)
			snapshot.culledNodes = m_PublishedDebugSnapshot.culledNodes;
		publishedFrameSerial = m_PublishedDebugFrameSerial;
	}
	const uint64_t drawCallFrameSerial =
		m_DrawCallStatsFrameSerial.load(std::memory_order_acquire);
	const uint64_t packed = drawCallFrameSerial == publishedFrameSerial
		? m_DrawCallStatsPacked.load(std::memory_order_relaxed)
		: 0u;
	snapshot.stats.preCullDrawCallCount = static_cast<uint32_t>(packed);
	snapshot.stats.culledDrawCallCount = static_cast<uint32_t>(packed >> 32u);
	snapshot.stats.drawnDrawCallCount =
		snapshot.stats.preCullDrawCallCount - snapshot.stats.culledDrawCallCount;
	return snapshot;
}

void VansGraphics::VansMainCameraVisibilityState::Reset()
{
	for (FrameSlot& slot : m_FrameSlots)
	{
		slot.debugCandidates.clear();
		slot.captureDebugCandidates = false;
		slot.gpuObjects.clear();
		slot.dispatchedNodeIds.clear();
		slot.dispatchedFrameSerial = 0;
		slot.pendingVisibilityReadback = false;
		slot.recordedFramePendingSubmission = false;
        // Leases may still protect submitted readers; only revoke logical readiness.
        slot.drawSnapshotProducerCommand=VK_NULL_HANDLE;slot.drawSnapshotRecorded=false;slot.drawSnapshotRead=slot.drawSnapshotSource=VK_NULL_HANDLE;
        slot.drawSnapshotCount=0;slot.drawSnapshotSerial=0;
	}
	m_Settings = VansMainCameraHiZCullSettings{};
	m_History = VansMainCameraHiZHistoryState{};
	m_Stats = VansMainCameraVisibilityStats{};
	m_DebugCaptureRequested.store(false, std::memory_order_relaxed);
	m_DebugCaptureFrames = 0;
	m_PendingCulledDebugNodes.clear();
	m_CurrentCullBySlot.clear();
	m_DrawVisibilityByProxy.Clear();
    ClearGpuDrawSource();
	m_CullHistoryByProxy.Clear();
	m_DrawCallStatsFrameSerial.store(0, std::memory_order_release);
	m_DrawCallStatsPacked.store(0, std::memory_order_relaxed);
	m_LastConsumedFrameSerial = 0;
	m_CurrentFrameSerial = 0;
	m_GpuDrawDecisions.clear();
	m_PreparedGpuDrawStatistics = 0;
	m_PreparedGpuDrawSerial = 0;
	m_FrameIndex = 0;
	m_ActiveFrameSlotIndex = 0;
	PublishDebugSnapshot(true);
    m_RetainedSourceLocations.Clear(); m_PreviousCullInputs.clear();
    m_DetailedSourceIndices.clear(); m_ActiveSourceIndices.clear(); m_SourceSceneEpoch=0;m_CurrentCullGeneration=0;

}

void VansGraphics::VansMainCameraVisibilityState::ReleaseGpuResources(VkDevice device)
{
    ClearGpuDrawSource();
	for (FrameSlot& slot : m_FrameSlots)
    {
        slot.drawReadLease.reset();slot.drawSourceLease.reset();slot.drawLeasedReadBuffer=VK_NULL_HANDLE;
        slot.drawSnapshotStorage.DestroyVulkanBuffer(device);slot.drawSnapshotCapacity=0;
		ReleaseSlotGpuResources(slot, device);
    }
	Reset();
}


void VansGraphics::VansMainCameraVisibilityState::ClearGpuDrawSource()
{
    m_GpuReadbackSource=m_GpuCommittedSnapshot=VK_NULL_HANDLE;
    m_GpuReadbackLease.reset();m_GpuCommittedLease.reset();
    m_GpuResultCount=m_GpuCommittedCount=0;
    m_GpuReadbackSerial=m_GpuCommittedSerial=0;
}

void VansGraphics::VansMainCameraVisibilityState::SetGpuDrawEnabled(bool enabled)
{
    if(m_GpuDrawEnabled==enabled)return;
    m_GpuDrawEnabled=enabled;ClearGpuDrawSource();
    for(auto& slot:m_FrameSlots)
    {
        slot.drawSnapshotProducerCommand=VK_NULL_HANDLE;slot.drawSnapshotRecorded=false;slot.drawSnapshotRead=slot.drawSnapshotSource=VK_NULL_HANDLE;
        slot.drawSnapshotCount=0;slot.drawSnapshotSerial=0;
    }
}

bool VansGraphics::VansMainCameraVisibilityState::RecordGpuDrawSnapshot(
    VansVKDevice& device,VansVKCommandBuffer& command)
{
    if(!m_GpuDrawEnabled)return false;
    auto& slot=ActiveSlot();
    if(slot.drawSnapshotRecorded)return true;
    const uint32_t count=m_DrawVisibilityByProxy.Empty()?0u:m_GpuResultCount;
    if(!m_DrawVisibilityByProxy.Empty() && count==0u)return false;
    slot.drawSnapshotSerial=m_LastConsumedFrameSerial;slot.drawSnapshotCount=count;
    if(count==0u)
    {
        slot.drawSnapshotRead=VK_NULL_HANDLE;slot.drawSnapshotSource=VK_NULL_HANDLE;
        slot.drawSnapshotRecorded=true;return true; // every lookup is unknown-visible
    }
    if(m_GpuReadbackSource!=VK_NULL_HANDLE && m_GpuReadbackSerial==m_LastConsumedFrameSerial)
    {
        VkDevice logical=device.GetLogicDevice();
        bool borrowedByOtherSlot=false;
        const auto target=slot.drawSnapshotStorage.GetNativeBuffer();
        for(uint32_t index=0;index<kFrameSlotCount;++index)
            if(index!=m_ActiveFrameSlotIndex && target!=VK_NULL_HANDLE &&
                m_FrameSlots[index].drawReadLease && m_FrameSlots[index].drawLeasedReadBuffer==target)
                borrowedByOtherSlot=true;
        if(count>slot.drawSnapshotCapacity || target==VK_NULL_HANDLE || borrowedByOtherSlot)
        {
            // A carried result may still be read by another in-flight frame. Its
            // lease preserves the old allocation; copy-on-write avoids overwrite.
            slot.drawSnapshotStorage.DestroyVulkanBuffer(logical);
            const uint32_t capacity=std::max(count,std::max(128u,slot.drawSnapshotCapacity*2u));
            slot.drawSnapshotCapacity=0;
            if(!slot.drawSnapshotStorage.CreatVulkanBuffer(logical,VkDeviceSize(capacity)*4u,VK_FORMAT_R32_UINT,
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT))
            {ClearGpuDrawSource();return false;}
            slot.drawSnapshotCapacity=capacity;
        }
        slot.drawSnapshotSource=m_GpuReadbackSource;slot.drawSourceLease=m_GpuReadbackLease;
        slot.drawSnapshotRead=slot.drawSnapshotStorage.GetNativeBuffer();
        slot.drawReadLease=slot.drawSnapshotStorage.RetainNativeResources();
        slot.drawLeasedReadBuffer=slot.drawSnapshotRead;
        if(slot.drawSnapshotSource==slot.drawSnapshotRead){ClearGpuDrawSource();return false;}
        VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        ready.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_TRANSFER_WRITE_BIT;
        ready.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
        command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT|VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT,{ready});
        command.CopyBuffer(slot.drawSnapshotSource,slot.drawSnapshotRead,0,0,VkDeviceSize(count)*4u);
        slot.drawSnapshotProducerCommand=command.GetVKCommandBuffer();
        ready.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;ready.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
        command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,{ready});
    }
    else if(m_GpuCommittedSnapshot!=VK_NULL_HANDLE && m_GpuCommittedSerial==m_LastConsumedFrameSerial &&
        m_GpuCommittedCount==count)
    {
        // CPU ShouldDraw retains this result when there is no new readback.
        // Reuse the same immutable allocation, not the now-rewritten cull slot.
        slot.drawSnapshotRead=m_GpuCommittedSnapshot;slot.drawReadLease=m_GpuCommittedLease;
        slot.drawLeasedReadBuffer=slot.drawSnapshotRead;
        slot.drawSnapshotSource=VK_NULL_HANDLE;
    }
    else return false; // known CPU cache but no matching GPU snapshot: use original CPU path
    slot.drawSnapshotRecorded=true;return true;
}

void VansGraphics::VansMainCameraVisibilityState::InitializeActiveVisibilityGpu(VansVKCommandBuffer& command)
{
    if(!m_GpuDrawEnabled || !HasActiveCandidates())return;
    auto& buffer=ActiveSlot().visibilityBuffer;
    if(buffer.GetNativeBuffer()==VK_NULL_HANDLE)return;
    VkMemoryBarrier before{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    before.srcAccessMask=VK_ACCESS_TRANSFER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
    before.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
    command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT,{before});
    command.FillBuffer(buffer.GetNativeBuffer(),0,VkDeviceSize(GetActiveCandidateCount())*4u,1u);
    before.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;before.dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
    command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,{before});
}

VansGraphics::VansMainCameraVisibilityState::DrawDecision
VansGraphics::VansMainCameraVisibilityState::EvaluateDraw(VansRenderProxyHandle proxy) const
{
	if (!proxy.IsValid()) return {};
	const auto* current = FindCurrentCull(proxy);
	if (!current)
	{
		const bool visible = m_RetainedSourceLocations.Find(proxy) == nullptr;
		return { {UINT32_MAX, visible ? 1u : 0u}, visible, 0u };
	}
	const bool counted = current->frustumVisible && current->hasHiZCandidate;
	const bool visible = current->frustumVisible && (!current->hasHiZCandidate || current->hiZ.visible);
	const uint64_t statistics = counted ? 1u + (current->hiZ.visible ? 0u : (uint64_t{1} << 32u)) : 0u;
	return { {current->hiZ.resultIndex, current->frustumVisible ? 1u : 0u}, visible, statistics };
}

const std::vector<glm::uvec2>& VansGraphics::VansMainCameraVisibilityState::PrepareGpuDrawDecisions(
	const VansDrawSubmissionList& submission)
{
	m_GpuDrawDecisions.clear();
	m_GpuDrawDecisions.reserve(submission.packets.size());
	m_PreparedGpuDrawStatistics = 0;
	m_PreparedGpuDrawSerial = m_CurrentFrameSerial;
	for (const auto& packet : submission.packets)
	{
		const auto decision = EvaluateDraw(packet.mainCameraProxy);
		m_GpuDrawDecisions.push_back(decision.gpu);
		m_PreparedGpuDrawStatistics += decision.statistics;
	}
	return m_GpuDrawDecisions;
}

void VansGraphics::VansMainCameraVisibilityState::ResolveGpuDrawPreparation(bool prepared)
{
	// 只提交成功准备所对应的统计；失败回退仍由普通 ShouldDraw 计数，禁止重复累计。
	if (prepared && m_PreparedGpuDrawSerial != 0 && m_PreparedGpuDrawSerial == m_CurrentFrameSerial &&
		m_PreparedGpuDrawStatistics != 0)
		m_DrawCallStatsPacked.fetch_add(m_PreparedGpuDrawStatistics, std::memory_order_relaxed);
	m_PreparedGpuDrawStatistics = 0;
	m_PreparedGpuDrawSerial = 0;
}

VkBuffer VansGraphics::VansMainCameraVisibilityState::GetGpuDrawSnapshotBuffer() const
{return ActiveSlot().drawSnapshotRecorded?ActiveSlot().drawSnapshotRead:VK_NULL_HANDLE;}
uint32_t VansGraphics::VansMainCameraVisibilityState::GetGpuDrawSnapshotCount() const
{return ActiveSlot().drawSnapshotRecorded?ActiveSlot().drawSnapshotCount:0u;}
uint64_t VansGraphics::VansMainCameraVisibilityState::GetGpuDrawSnapshotSourceSerial() const
{return ActiveSlot().drawSnapshotRecorded?ActiveSlot().drawSnapshotSerial:0u;}

void VansGraphics::VansMainCameraVisibilityState::ResolveGpuDrawSnapshot(bool submitted)
{
    auto& slot=ActiveSlot();
    if(!m_GpuDrawEnabled)return;
    if(slot.drawSnapshotRecorded)
    {
        if(submitted)
        {
            m_GpuCommittedSnapshot=slot.drawSnapshotRead;m_GpuCommittedLease=slot.drawReadLease;
            m_GpuCommittedCount=slot.drawSnapshotCount;m_GpuCommittedSerial=slot.drawSnapshotSerial;
            m_GpuReadbackSource=VK_NULL_HANDLE;m_GpuReadbackLease.reset();m_GpuReadbackSerial=0;
        }
        else ClearGpuDrawSource(); // partial copy/cull completion cannot publish a new snapshot
    }
    else if(slot.recordedFramePendingSubmission)
    {
        // The original source may now be overwritten by this frame's cull.
        // Keep only a committed snapshot whose serial still matches the CPU cache.
        m_GpuReadbackSource=VK_NULL_HANDLE;m_GpuReadbackLease.reset();m_GpuReadbackSerial=0;
    }
    slot.drawSnapshotProducerCommand=VK_NULL_HANDLE;slot.drawSnapshotRecorded=false;
}

void VansGraphics::VansMainCameraVisibilityState::AppendGpuDrawSnapshotProducerResources(VansFrameSubmitNode& node,VkCommandBuffer producer) const
{
    const auto& slot=ActiveSlot();
    if(!slot.drawSnapshotRecorded || slot.drawSnapshotSource==VK_NULL_HANDLE || !slot.drawSnapshotCount ||
        slot.drawSnapshotProducerCommand!=producer)return;
    node.resources.push_back({"MainOpaque.VisibilityRetiredSource",VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_READ_BIT,
        VK_IMAGE_LAYOUT_UNDEFINED,false,false,true,false,VansPhysicalResourceIdentity::ForBuffer(slot.drawSnapshotSource)});
    node.resources.push_back({"MainOpaque.VisibilitySnapshot",VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,
        VK_IMAGE_LAYOUT_UNDEFINED,false,true,true,false,VansPhysicalResourceIdentity::ForBuffer(slot.drawSnapshotRead)});
}

void VansGraphics::VansMainCameraVisibilityState::AppendGpuDrawSnapshotReadResources(VansFrameSubmitNode& node) const
{
    const auto& slot=ActiveSlot();
    if(!slot.drawSnapshotRecorded || slot.drawSnapshotRead==VK_NULL_HANDLE || !slot.drawSnapshotCount)return;
    node.resources.push_back({"MainOpaque.VisibilitySnapshot",VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_SHADER_READ_BIT,
        VK_IMAGE_LAYOUT_UNDEFINED,false,false,true,false,VansPhysicalResourceIdentity::ForBuffer(slot.drawSnapshotRead)});
}
