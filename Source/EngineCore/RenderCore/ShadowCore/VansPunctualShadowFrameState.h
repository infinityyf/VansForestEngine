#pragma once

#include "VansPunctualShadowManager.h"
#include "../VansRenderSceneSnapshot.h"
#include "VansShadowCasterStore.h"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <memory>
#include <unordered_map>

namespace VansTests { struct VansPunctualShadowFrameAccess; struct VansPunctualShadowDeltaAccess; }

namespace VansGraphics
{
	// Render-backend-owned punctual-shadow runtime. Main publishes only immutable
	// inputs; this object owns residency, atlas allocation, jobs,
	// submission acknowledgement and the thread-safe diagnostics snapshot.
	class VansPunctualShadowFrameState final
	{
	public:
		VansPunctualShadowFrameState() = default;

		VansPunctualShadowFrameState(const VansPunctualShadowFrameState&) = delete;
		VansPunctualShadowFrameState& operator=(const VansPunctualShadowFrameState&) = delete;

		void NotifyRenderJobsSubmitted();

		const std::vector<VansPunctualShadowGPU>& GetGPUShadowData() const
		{
			return m_Manager.GetGPUShadowData();
		}
		const std::vector<VansPunctualShadowViewGPU>& GetGPUShadowViews() const
		{
			return m_Manager.GetGPUShadowViews();
		}

		void RequestDebugPreview();
		bool ConsumeDebugPreviewRefreshRequest();
        // 请求下一次准备边界发布，借用上次不可变结果；首次发布前为空。
        std::shared_ptr<const VansPunctualShadowDebugSnapshot> RequestDebugSnapshot() const;

	private:
		friend class VansVKDevice;
		friend struct VansTests::VansPunctualShadowFrameAccess;
		friend struct VansTests::VansPunctualShadowDeltaAccess;
		// 只消费 VansRenderFrameBuilder 已校验、由 submission 接管的快照。
		void PreparePublishedFrame(VansRenderSceneFrameSnapshot& snapshot, std::uint64_t frameIndex,
            const VansShadowCasterStore& casters,
            const std::vector<std::uint64_t>& changedMaterialIdentities = {});
		void ApplyCasterChanges(const VansShadowCasterStore& casters);
        void InvalidateMaterialContents(const std::vector<std::uint64_t>& identities,const VansShadowCasterStore& casters);
		void BuildCasterLists(
			const VansShadowCasterStore& casters,
			std::vector<VansPunctualShadowRenderJob>& jobs);
		void ResolveLightMetaIndices(
			const std::vector<VansPunctualShadowLightInput>& inputs,
			VansRenderLightFrameData& lightFrame) const;
        void PublishRequestedDebugSnapshot();

		VansPunctualShadowManager m_Manager;
		std::vector<std::uint32_t> m_CasterCandidates;
        std::vector<VansRenderAABB> m_SubmittedDrawBounds, m_PendingDrawBounds;
        void InvalidateResidentMaterialContents(std::uint64_t materialIdentity);
        // Per-face candidate lists are immutable until the GPU submission is accepted.
        using Materials = std::vector<std::uint64_t>;
        std::vector<Materials> m_JobMaterialIdentities;
        std::unordered_map<std::uint32_t, std::array<Materials, 6>> m_ResidentLightMaterials;
        std::unordered_map<std::uint64_t, std::unordered_map<std::uint32_t, std::uint8_t>> m_MaterialResidentLights;
		std::uint64_t m_SceneEpoch = 0;
		bool m_HasSceneEpoch = false;

		std::atomic_bool m_DebugPreviewRequested{ false };
		std::uint32_t m_DebugPreviewHeartbeat = 0;
		bool m_DebugPreviewForceRefresh = true;
		mutable std::mutex m_DebugSnapshotMutex;
        mutable std::atomic_bool m_DebugSnapshotRequested{false};
        std::shared_ptr<const VansPunctualShadowDebugSnapshot> m_PublishedDebugSnapshot;
	};
}
