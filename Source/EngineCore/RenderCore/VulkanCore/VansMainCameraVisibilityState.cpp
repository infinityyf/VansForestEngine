#include "VansMainCameraVisibilityState.h"

#include "../VansRenderFrame.h"
#include "VansVKDevice.h"
#include "VansFrameSubmitOrchestrator.h"
#include "../../RuntimeCore/VansFramePhase.h"
#include "../../Util/VansLog.h"
#include "../../Util/VansProfiler.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <utility>

namespace
{
	bool NearlyEqual(float a, float b, float epsilon)
	{
		return std::abs(a - b) <= epsilon;
	}

	glm::vec3 SafeNormalize(const glm::vec3& v, const glm::vec3& fallback)
	{
		const float len2 = glm::dot(v, v);
		return len2 > 1.0e-8f ? glm::normalize(v) : fallback;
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
	const char* randomReadSetting=std::getenv("FORESTENGINE_MAIN_CAMERA_VISIBILITY_RANDOM_READ");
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

bool VansGraphics::VansMainCameraVisibilityState::ConsumeActiveReadback()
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

	{
		VANS_PROFILE_SCOPE("Visibility::MainCamera.ReadbackInvalidate", Vans::ProfileCategory::RenderPrepare);
		slot.visibilityBuffer.InvalidateMappedRange(0, sizeof(uint32_t) * count);
	}
	const auto* visibility = static_cast<const uint32_t*>(slot.visibilityBuffer.GetMappedPtr());
	{
		VANS_PROFILE_SCOPE("Visibility::MainCamera.ReadbackReset", Vans::ProfileCategory::RenderPrepare);
		m_DrawVisibilityByNodeId.clear();
	}
	uint32_t culledCount = 0;
	size_t debugCount = 0;
	{
		VANS_PROFILE_SCOPE("Visibility::MainCamera.ReadbackDecodeDebug", Vans::ProfileCategory::RenderPrepare);
		for (uint32_t index = 0; index < count; ++index)
		{
			const bool visible = visibility[index] != 0;
			const uint64_t nodeId = slot.dispatchedNodeIds[index];
			m_DrawVisibilityByNodeId[nodeId] = {visible,index};
			if (!visible)
			{
				++culledCount;
				if (index < slot.candidates.size())
				{
					const VansMainCameraCullCandidate& candidate = slot.candidates[index];
					if (debugCount == m_PendingCulledDebugNodes.size())
						m_PendingCulledDebugNodes.emplace_back();
					auto& debugNode = m_PendingCulledDebugNodes[debugCount++];
					debugNode.nodeId = nodeId;
					debugNode.nodeName = candidate.nodeName;
					debugNode.cullClass = candidate.cullClass;
					debugNode.bounds = candidate.bounds;
				}
			}
		}
	}
	m_PendingCulledDebugNodes.resize(debugCount);
	m_Stats.hizCulledCount = culledCount;
	m_LastConsumedFrameSerial = slot.dispatchedFrameSerial;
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

void VansGraphics::VansMainCameraVisibilityState::UpdateHistory(
	const VansRenderViewSnapshot& viewSnapshot)
{
	VANS_PROFILE_SCOPE("Visibility::MainCamera.UpdateHistory", Vans::ProfileCategory::RenderPrepare);
	const glm::uvec2 extent{ viewSnapshot.viewportWidth, viewSnapshot.viewportHeight };
	const glm::mat4 viewProjection = viewSnapshot.projection * viewSnapshot.view;
	const glm::vec3 cameraPosition = viewSnapshot.position;
	const glm::vec3 cameraForward = SafeNormalize(
		viewSnapshot.forward,
		glm::vec3(0.0f, 0.0f, -1.0f));

	bool invalidate = !m_History.hasValidHistory;
	if (m_History.hasValidHistory)
	{
		const VansMainCameraHiZCullSettings& settings = m_Settings;
		const float moved = glm::length(cameraPosition - m_History.previousCameraPosition);
		const float dotForward = std::clamp(glm::dot(cameraForward, m_History.previousCameraForward), -1.0f, 1.0f);
		const float angle = std::acos(dotForward);
		invalidate |= moved > settings.cameraMotionDisableDistance;
		invalidate |= angle > settings.cameraMotionDisableAngleRadians;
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
		m_DrawVisibilityByNodeId.clear();
        ClearGpuDrawSource();
	}
	else if (m_History.invalidFrames > 0)
	{
		--m_History.invalidFrames;
	}

	m_History.previousViewProjection = viewProjection;
	m_History.previousCameraPosition = cameraPosition;
	m_History.previousCameraForward = cameraForward;
	m_History.previousExtent = extent;
	m_History.previousFov = viewSnapshot.fieldOfViewRadians;
	m_History.previousNearClip = viewSnapshot.nearClip;
	m_History.previousFarClip = viewSnapshot.farClip;
	m_History.hasValidHistory = true;
	m_Stats.historyValid = m_History.invalidFrames == 0;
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
	const VansRenderClipFrustum& frustum)
{
	if (!input.proxy.IsValid() || !input.hasBounds || !input.bounds.IsValid())
	{
		if (input.proxy.IsValid())
			m_CurrentCullByNodeId[MakeRenderProxyStableId(input.proxy)].frustumVisible = true;
		++m_Stats.forcedVisibleCount;
		return;
	}
	const VansRenderBounds& bounds = input.bounds;
	const uint64_t nodeId = MakeRenderProxyStableId(input.proxy);
	const bool frustumVisible = frustum.Intersects(bounds);
	auto& current = m_CurrentCullByNodeId[nodeId];
	current.frustumVisible = frustumVisible;
	if (!frustumVisible)
		return;

	++m_Stats.frustumVisibleCount;
	if (!ShouldCullClassRunHiZ(input.cullClass))
		return;

	uint32_t flags = 0;
	if (input.cullClass == VansMainCameraCullClass::Transparent)
		flags |= VANS_MAIN_CAMERA_CULL_TRANSPARENT;

	auto [entry, inserted] = m_CullHistoryByNodeId.try_emplace(nodeId);
	auto& history = entry->second;
	if (inserted || RenderBoundsChanged(bounds, history.bounds, 1.0e-3f))
	{
		history.bounds = bounds;
		history.forcedFrames = std::max(m_Settings.forceVisibleFramesAfterChange, 1u);
	}

	if (history.forcedFrames > 0)
	{
		flags |= VANS_MAIN_CAMERA_CULL_FORCE_VISIBLE;
		--history.forcedFrames;
		++m_Stats.forcedVisibleCount;
	}

	if (m_History.invalidFrames > 0)
		flags |= VANS_MAIN_CAMERA_CULL_FORCE_VISIBLE;

	const uint32_t refreshEvery = std::max(m_Settings.refreshCulledEveryNFrames, 1u);
	if ((m_FrameIndex % refreshEvery) == 0)
		flags |= VANS_MAIN_CAMERA_CULL_FORCE_VISIBLE;

	const auto candidateIndex = static_cast<uint32_t>(slot.gpuObjects.size());
	if (candidateIndex == slot.candidates.size())
		slot.candidates.emplace_back();
	auto& candidate = slot.candidates[candidateIndex];
	candidate.nodeId = nodeId;
	candidate.nodeName = input.nodeName;
	candidate.bounds = bounds;
	candidate.cullClass = input.cullClass;
	candidate.flags = flags;
	candidate.visibilityIndex = candidateIndex;

	VansMainCameraCullObjectGPU gpuObject;
	gpuObject.center = glm::vec4(bounds.obb.center, 1.0f);
	gpuObject.axisXHalf = glm::vec4(bounds.obb.axisX * bounds.obb.halfExtent.x, 0.0f);
	gpuObject.axisYHalf = glm::vec4(bounds.obb.axisY * bounds.obb.halfExtent.y, 0.0f);
	gpuObject.axisZHalf = glm::vec4(bounds.obb.axisZ * bounds.obb.halfExtent.z, 0.0f);
	gpuObject.nodeIndex = candidate.visibilityIndex;
	gpuObject.flags = flags;

	current.hasHiZCandidate = true;
	slot.gpuObjects.push_back(gpuObject);
	slot.dispatchedNodeIds.push_back(nodeId);
}

void VansGraphics::VansMainCameraVisibilityState::PrepareFrame(
	const VansRenderViewSnapshot& view,
	const VansRenderSceneFrameSnapshot& sceneSnapshot,
	uint32_t frameSlotIndex,
	uint64_t frameSerial)
{
	VANS_ASSERT_FRAME_PHASE(VansFramePhase::RenderThreadConsume);
	m_ActiveFrameSlotIndex = frameSlotIndex % kFrameSlotCount;
	m_CurrentFrameSerial = frameSerial;
	FrameSlot& slot = ActiveSlot();
    // The existing slot fence has retired before PrepareFrame. Other slots keep
    // their own read leases; a carry-over cache must not be overwritten in place.
    slot.drawReadLease.reset();slot.drawSourceLease.reset();slot.drawLeasedReadBuffer=VK_NULL_HANDLE;
    slot.drawSnapshotRead=slot.drawSnapshotSource=VK_NULL_HANDLE;
    slot.drawSnapshotCount=0;slot.drawSnapshotSerial=0;slot.drawSnapshotProducerCommand=VK_NULL_HANDLE;slot.drawSnapshotRecorded=false;

	const bool readbackConsumed = ConsumeActiveReadback();
	{
		VANS_PROFILE_SCOPE("Visibility::MainCamera.ResetCandidates", Vans::ProfileCategory::RenderPrepare);
		// The previous readback is consumed. Reuse candidate strings in
		// this retired slot while building the new dispatch order.
		slot.gpuObjects.clear();
		slot.dispatchedNodeIds.clear();
		m_CurrentCullByNodeId.clear();
	}
	m_Stats.candidateCount = 0;
	m_Stats.frustumVisibleCount = 0;
	m_Stats.forcedVisibleCount = 0;
	m_Settings = sceneSnapshot.mainCameraHiZCullSettings;
	m_Stats.enabled = sceneSnapshot.sceneReady && m_Settings.enabled;
	m_DrawCallStatsFrameSerial.store(frameSerial, std::memory_order_release);
	m_DrawCallStatsPacked.store(0, std::memory_order_relaxed);

	if (!m_Stats.enabled)
	{
		slot.candidates.clear();
		m_DrawVisibilityByNodeId.clear();
        ClearGpuDrawSource();
		m_PendingCulledDebugNodes.clear();
		m_CullHistoryByNodeId.clear();
		m_History = VansMainCameraHiZHistoryState{};
		m_Stats.historyValid = false;
		m_Stats.hizCulledCount = 0;
		for (FrameSlot& frameSlot : m_FrameSlots)
		{
			frameSlot.pendingVisibilityReadback = false;
			frameSlot.recordedFramePendingSubmission = false;
		}
		PublishDebugSnapshot(true);
		return;
	}

	UpdateHistory(view);

	const glm::mat4 viewProjection = view.projection * view.view;
	const VansRenderClipFrustum frustum(viewProjection);
	{
		VANS_PROFILE_SCOPE("Visibility::MainCamera.CandidateLoop", Vans::ProfileCategory::RenderPrepare);
		for (const VansRenderMainCameraCullInput& input : sceneSnapshot.mainCameraCullInputs)
			AppendCandidate(slot, input, frustum);
	}

	slot.candidates.resize(slot.gpuObjects.size());
	m_Stats.candidateCount = static_cast<uint32_t>(slot.candidates.size());
	++m_FrameIndex;
	PublishDebugSnapshot(readbackConsumed);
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
	return !ActiveSlot().candidates.empty();
}

bool VansGraphics::VansMainCameraVisibilityState::HasRecordedActiveCull() const
{return ActiveSlot().recordedFramePendingSubmission;}

uint32_t VansGraphics::VansMainCameraVisibilityState::GetActiveCandidateCount() const
{
	return static_cast<uint32_t>(ActiveSlot().candidates.size());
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

bool VansGraphics::VansMainCameraVisibilityState::ShouldDraw(VansRenderProxyHandle proxy)
{
	if (!m_Settings.enabled || !proxy.IsValid())
		return true;
	const uint64_t nodeId = MakeRenderProxyStableId(proxy);
	const auto current = m_CurrentCullByNodeId.find(nodeId);
	if (current != m_CurrentCullByNodeId.end() && !current->second.frustumVisible)
		return false;
	const auto visibilityIt = m_DrawVisibilityByNodeId.find(nodeId);
	const bool visible = visibilityIt == m_DrawVisibilityByNodeId.end()
		? true
		: visibilityIt->second.visible;
	if (current == m_CurrentCullByNodeId.end() || !current->second.hasHiZCandidate)
		return visible;

	const uint64_t preCullIncrement = 1u;
	const uint64_t culledIncrement = visible ? 0u : (uint64_t{ 1 } << 32u);
	m_DrawCallStatsPacked.fetch_add(
		preCullIncrement | culledIncrement,
		std::memory_order_relaxed);
	return visible;
}

void VansGraphics::VansMainCameraVisibilityState::MarkDispatched()
{
	FrameSlot& slot = ActiveSlot();
	// Candidate preparation emitted the dense IDs in dispatch order.
	slot.dispatchedFrameSerial = m_CurrentFrameSerial;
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
VansGraphics::VansMainCameraVisibilityState::GetDebugSnapshot() const
{
	VansMainCameraVisibilityDebugSnapshot snapshot;
	uint64_t publishedFrameSerial = 0;
	{
		std::lock_guard<std::mutex> lock(m_DebugMutex);
		snapshot = m_PublishedDebugSnapshot;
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
		slot.candidates.clear();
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
	m_PendingCulledDebugNodes.clear();
	m_CurrentCullByNodeId.clear();
	m_DrawVisibilityByNodeId.clear();
    ClearGpuDrawSource();
	m_CullHistoryByNodeId.clear();
	m_DrawCallStatsFrameSerial.store(0, std::memory_order_release);
	m_DrawCallStatsPacked.store(0, std::memory_order_relaxed);
	m_LastConsumedFrameSerial = 0;
	m_CurrentFrameSerial = 0;
	m_FrameIndex = 0;
	m_ActiveFrameSlotIndex = 0;
	PublishDebugSnapshot(true);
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
    const uint32_t count=m_DrawVisibilityByNodeId.empty()?0u:m_GpuResultCount;
    if(!m_DrawVisibilityByNodeId.empty() && count==0u)return false;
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

glm::uvec2 VansGraphics::VansMainCameraVisibilityState::GetGpuDrawDecision(VansRenderProxyHandle proxy) const
{
    if(!m_Settings.enabled || !proxy.IsValid())return {UINT32_MAX,1u};
    const auto id=MakeRenderProxyStableId(proxy);
    const auto current=m_CurrentCullByNodeId.find(id);
    if(current!=m_CurrentCullByNodeId.end() && !current->second.frustumVisible)return {UINT32_MAX,0u};
    const auto known=m_DrawVisibilityByNodeId.find(id);
    return {known==m_DrawVisibilityByNodeId.end()?UINT32_MAX:known->second.resultIndex,1u};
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
