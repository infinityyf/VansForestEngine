#pragma once

#include "../VansMainCameraVisibility.h"
#include "../VansRenderProxyLookup.h"
#include "VansVKBuffer.h"

#include <array>
#include <atomic>
#include <mutex>

namespace VansGraphics
{
	class VansVKDevice;
	class VansRenderWorld;
    class VansVKCommandBuffer;
	class VansVKImage;
	class VansComputeShader;
    struct VansFrameSubmitNode;
	struct VansDrawSubmissionList;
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
			VansRenderWorld& renderWorld,
			uint32_t frameSlotIndex,
			uint64_t frameSerial);
		bool UploadActiveCandidates(VansVKDevice& device);
		void InitializeHiZCullPass();
		void ReleaseHiZCullPassAtIdle();
		void RecordHiZCull(VansVKDevice& device, VansVKCommandBuffer& commands, VansVKImage* hzb,
			uint32_t mipCount, VkDescriptorSetLayout globalLayout, VkDescriptorSet globalSet,
			uint32_t frameIndex, const glm::mat4& depthSourceView);
		void MarkDispatched(const glm::mat4& depthSourceView);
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
		const std::vector<glm::uvec2>& PrepareGpuDrawDecisions(const VansDrawSubmissionList& submission);
		void ResolveGpuDrawPreparation(bool prepared);
        VkBuffer GetGpuDrawSnapshotBuffer() const;
        uint32_t GetGpuDrawSnapshotCount() const;
        uint64_t GetGpuDrawSnapshotSourceSerial() const;
        void AppendGpuDrawSnapshotProducerResources(VansFrameSubmitNode& node,VkCommandBuffer producer) const;
        void AppendGpuDrawSnapshotReadResources(VansFrameSubmitNode& node) const;

		VansMainCameraVisibilityDebugSnapshot GetDebugSnapshot(bool includeCulledNodes = true) const;
		void Reset();
		void ReleaseGpuResources(VkDevice device);

	private:
		friend struct VansMainCameraVisibilityTestAccess;

		struct HiZSourcePose final
		{
			glm::vec3 position{0.0f};
			glm::vec3 forward{0.0f, 0.0f, -1.0f};
		};

		struct FrameSlot final
		{
			std::vector<VansMainCameraHiZCulledNodeDebug> debugCandidates;
			std::vector<VansMainCameraCullObjectGPU> gpuObjects;
			std::vector<uint64_t> dispatchedNodeIds;
			VansVKBuffer cullObjectBuffer;
			VansVKBuffer visibilityBuffer;
			uint32_t bufferCapacity = 0;
			uint64_t dispatchedFrameSerial = 0;
			HiZSourcePose dispatchedSourcePose;
			bool periodicRefresh = false;
			bool captureDebugCandidates = false;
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
		bool ConsumeActiveReadback(const VansRenderViewSnapshot& view);
        void ClearGpuDrawSource();
        void ResolveGpuDrawSnapshot(bool submitted);

		bool IsCameraMotionCompatible(const VansRenderViewSnapshot& view, const HiZSourcePose& source) const;
		bool UpdateHistory(const VansRenderViewSnapshot& view, bool occlusionPolicyChanged);
		void ClearRetiredResult();
		void InvalidateHiZResults();
		bool ShouldCullClassRunHiZ(VansMainCameraCullClass cullClass) const;
		void AppendCandidate(
			FrameSlot& slot,
			const VansRenderMainCameraCullInput& input,
			const VansRenderClipFrustum& frustum,
			const VansRenderSceneFrameSnapshot& sceneSnapshot,
			const VansRenderWorld& renderWorld);
		void RefreshPublishedSources(const VansRenderSceneFrameSnapshot& snapshot);
		void PublishDebugSnapshot(bool publishCulledNodes);

		std::array<FrameSlot, kFrameSlotCount> m_FrameSlots;
		VansComputeShader* m_HiZCullShader = nullptr;
		VkDescriptorSetLayout m_HiZCullLayout = VK_NULL_HANDLE;
		std::vector<VkDescriptorSet> m_HiZCullSets;
		VansMainCameraHiZCullSettings m_Settings;
		VansMainCameraHiZHistoryState m_History;
		VansMainCameraVisibilityStats m_Stats;
		std::vector<VansMainCameraHiZCulledNodeDebug> m_PendingCulledDebugNodes;
		struct DrawVisibilityRecord
		{
			bool visible = true;
			uint32_t resultIndex = UINT32_MAX;
		};
		struct CurrentCullRecord
		{
			std::uint32_t generation = 0;
			std::uint64_t visibilityGeneration = 0;
			bool frustumVisible = true;
			bool hasHiZCandidate = false;
			DrawVisibilityRecord hiZ;
		};
		const CurrentCullRecord* FindCurrentCull(VansRenderProxyHandle proxy) const;
		struct DrawDecision
		{
			glm::uvec2 gpu{ UINT32_MAX, 1u };
			bool visible = true;
			uint64_t statistics = 0;
		};
		DrawDecision EvaluateDraw(VansRenderProxyHandle proxy) const;
		std::vector<glm::uvec2> m_GpuDrawDecisions;
		uint64_t m_PreparedGpuDrawStatistics = 0;
		uint64_t m_PreparedGpuDrawSerial = 0;
		std::vector<CurrentCullRecord> m_CurrentCullBySlot;
		std::vector<VansRenderProxyHandle> m_StaticVisibilityQuery;
		struct RetainedSourceLocations {std::vector<std::size_t> inputs;};
		VansRenderProxyLookup<RetainedSourceLocations> m_RetainedSourceLocations;
		VansRenderPublishedArray<VansRenderMainCameraCullInput> m_PreviousCullInputs;
		std::vector<std::size_t> m_DetailedSourceIndices,m_ActiveSourceIndices;
		std::uint64_t m_SourceSceneEpoch=0;
		std::uint64_t m_CurrentCullGeneration=0;
        VansRenderProxyLookup<DrawVisibilityRecord> m_DrawVisibilityByProxy;
		HiZSourcePose m_RetiredSourcePose;
        bool m_GpuDrawEnabled=false;
        VkBuffer m_GpuReadbackSource=VK_NULL_HANDLE,m_GpuCommittedSnapshot=VK_NULL_HANDLE;
        VansVKResourceLifetime::Lease m_GpuReadbackLease,m_GpuCommittedLease;
        uint32_t m_GpuResultCount=0,m_GpuCommittedCount=0;
        uint64_t m_GpuReadbackSerial=0,m_GpuCommittedSerial=0;

		struct CullHistory
		{
			VansRenderOBB bounds;
			uint32_t forcedFrames = 0;
			uint32_t lastCandidateFrame = 0;
			uint64_t firstCompatibleSerial = 0;
			uint64_t boundsRevision = 0;
		};
		VansRenderProxyLookup<CullHistory> m_CullHistoryByProxy;
		std::atomic<uint64_t> m_DrawCallStatsPacked{ 0 };
		std::atomic<uint64_t> m_DrawCallStatsFrameSerial{ 0 };
		uint64_t m_LastConsumedFrameSerial = 0;
		uint64_t m_CurrentFrameSerial = 0;
		uint32_t m_FrameIndex = 0;
		uint32_t m_ActiveFrameSlotIndex = 0;

		mutable std::mutex m_DebugMutex;
		mutable std::atomic<bool> m_DebugCaptureRequested{ false };
		uint32_t m_DebugCaptureFrames = 0;
		VansMainCameraVisibilityDebugSnapshot m_PublishedDebugSnapshot;
		uint64_t m_PublishedDebugFrameSerial = 0;
	};
}
