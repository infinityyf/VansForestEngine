#pragma once

#include "../VansMainCameraVisibility.h"
#include "VansVKBuffer.h"

#include <array>
#include <atomic>
#include <mutex>
#include <unordered_map>

namespace VansGraphics
{
	class VansVKDevice;
    class VansVKCommandBuffer;
    struct VansFrameSubmitNode;
	struct VansRenderViewSnapshot;

	// Vulkan backend owner for main-camera HiZ history, frame-slot GPU resources,
	// visibility results and diagnostics. Scene contributes only immutable inputs.
	class VansMainCameraVisibilityState final
	{
	public:
		static constexpr uint32_t kFrameSlotCount = 2;

		void PrepareFrame(
			const VansRenderViewSnapshot& view,
			const VansRenderSceneFrameSnapshot& sceneSnapshot,
			uint32_t frameSlotIndex,
			uint64_t frameSerial);
		bool UploadActiveCandidates(VansVKDevice& device);
		void MarkDispatched();
		void ResolveRecordedFrameSubmission(bool submitted);

		bool HasActiveCandidates() const;
        bool HasRecordedActiveCull() const;
		uint32_t GetActiveCandidateCount() const;
		uint32_t GetActiveFrameSlotIndex() const { return m_ActiveFrameSlotIndex; }
		VansVKBuffer& GetActiveCullObjectBuffer();
		VansVKBuffer& GetActiveVisibilityBuffer();
		const VansMainCameraHiZCullSettings& GetActiveSettings() const { return m_Settings; }

		bool ShouldDraw(VansRenderProxyHandle proxy);
        // Same N-2 owner input as ShouldDraw: metadata only, never CPU result bits.
        void SetGpuDrawEnabled(bool enabled);
        bool RecordGpuDrawSnapshot(VansVKDevice& device,VansVKCommandBuffer& command);
        void InitializeActiveVisibilityGpu(VansVKCommandBuffer& command);
        glm::uvec2 GetGpuDrawDecision(VansRenderProxyHandle proxy) const;
        VkBuffer GetGpuDrawSnapshotBuffer() const;
        uint32_t GetGpuDrawSnapshotCount() const;
        uint64_t GetGpuDrawSnapshotSourceSerial() const;
        void AppendGpuDrawSnapshotProducerResources(VansFrameSubmitNode& node,VkCommandBuffer producer) const;
        void AppendGpuDrawSnapshotReadResources(VansFrameSubmitNode& node) const;

		VansMainCameraVisibilityDebugSnapshot GetDebugSnapshot() const;
		void Reset();
		void ReleaseGpuResources(VkDevice device);

	private:
		struct FrameSlot final
		{
			std::vector<VansMainCameraCullCandidate> candidates;
			std::vector<VansMainCameraCullObjectGPU> gpuObjects;
			std::vector<uint64_t> dispatchedNodeIds;
			VansVKBuffer cullObjectBuffer;
			VansVKBuffer visibilityBuffer;
			uint32_t bufferCapacity = 0;
			uint64_t dispatchedFrameSerial = 0;
			bool pendingVisibilityReadback = false;
			bool recordedFramePendingSubmission = false;
            VansVKBuffer drawSnapshotStorage;
            uint32_t drawSnapshotCapacity=0,drawSnapshotCount=0;
            uint64_t drawSnapshotSerial=0;
            VkBuffer drawSnapshotRead=VK_NULL_HANDLE,drawSnapshotSource=VK_NULL_HANDLE;
            VansVKResourceLifetime::Lease drawReadLease,drawSourceLease;
            VkBuffer drawLeasedReadBuffer=VK_NULL_HANDLE; // kept through Reset until this slot retires
            bool drawSnapshotRecorded=false;
            VkCommandBuffer drawSnapshotProducerCommand=VK_NULL_HANDLE;

		};

		FrameSlot& ActiveSlot();
		const FrameSlot& ActiveSlot() const;
		bool EnsureActiveGpuResources(VansVKDevice& device, uint32_t candidateCount);
		void ReleaseSlotGpuResources(FrameSlot& slot, VkDevice device);
		bool ConsumeActiveReadback();
        void ClearGpuDrawSource();
        void ResolveGpuDrawSnapshot(bool submitted);

		void UpdateHistory(const VansRenderViewSnapshot& view);
		bool ShouldCullClassRunHiZ(VansMainCameraCullClass cullClass) const;
		void AppendCandidate(
			FrameSlot& slot,
			const VansRenderMainCameraCullInput& input,
			const VansRenderClipFrustum& frustum);
		void PublishDebugSnapshot(bool publishCulledNodes);

		std::array<FrameSlot, kFrameSlotCount> m_FrameSlots;
		VansMainCameraHiZCullSettings m_Settings;
		VansMainCameraHiZHistoryState m_History;
		VansMainCameraVisibilityStats m_Stats;
		std::vector<VansMainCameraHiZCulledNodeDebug> m_PendingCulledDebugNodes;
		struct CurrentCullRecord
		{
			bool frustumVisible = true;
			bool hasHiZCandidate = false;
		};
		std::unordered_map<uint64_t, CurrentCullRecord> m_CurrentCullByNodeId;
        struct DrawVisibilityRecord { bool visible=true;uint32_t resultIndex=UINT32_MAX; };
        std::unordered_map<uint64_t,DrawVisibilityRecord> m_DrawVisibilityByNodeId;
        bool m_GpuDrawEnabled=false;
        VkBuffer m_GpuReadbackSource=VK_NULL_HANDLE,m_GpuCommittedSnapshot=VK_NULL_HANDLE;
        VansVKResourceLifetime::Lease m_GpuReadbackLease,m_GpuCommittedLease;
        uint32_t m_GpuResultCount=0,m_GpuCommittedCount=0;
        uint64_t m_GpuReadbackSerial=0,m_GpuCommittedSerial=0;

		struct CullHistory
		{
			VansRenderBounds bounds;
			uint32_t forcedFrames = 0;
		};
		std::unordered_map<uint64_t, CullHistory> m_CullHistoryByNodeId;
		std::atomic<uint64_t> m_DrawCallStatsPacked{ 0 };
		std::atomic<uint64_t> m_DrawCallStatsFrameSerial{ 0 };
		uint64_t m_LastConsumedFrameSerial = 0;
		uint64_t m_CurrentFrameSerial = 0;
		uint32_t m_FrameIndex = 0;
		uint32_t m_ActiveFrameSlotIndex = 0;

		mutable std::mutex m_DebugMutex;
		VansMainCameraVisibilityDebugSnapshot m_PublishedDebugSnapshot;
		uint64_t m_PublishedDebugFrameSerial = 0;
	};
}
