#pragma once

#include "VansPunctualShadowManager.h"
#include "../VansRenderSceneSnapshot.h"
#include "../GeometryCore/VansRenderBoundsIndex.h"
#include "../VansRenderProxyLookup.h"

#include <atomic>
#include <cstdint>
#include <mutex>

namespace VansTests { struct VansPunctualShadowFrameAccess; }

namespace VansGraphics
{
	// Render-backend-owned punctual-shadow runtime. Main publishes only immutable
	// inputs; this object owns residency, atlas allocation, caster history, jobs,
	// submission acknowledgement and the thread-safe diagnostics snapshot.
	class VansPunctualShadowFrameState final
	{
	public:
		VansPunctualShadowFrameState();

		VansPunctualShadowFrameState(const VansPunctualShadowFrameState&) = delete;
		VansPunctualShadowFrameState& operator=(const VansPunctualShadowFrameState&) = delete;

		const VansRenderShadowCasterInput* FindCaster(VansRenderProxyHandle proxy) const
		{
			const auto* found = m_Casters.Find(proxy);
			return found ? &found->input : nullptr;
		}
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
		VansPunctualShadowDebugSnapshot CaptureDebugSnapshot() const;
		std::uint32_t GetTotalAtlasPages() const;

	private:
		friend class VansVKDevice;
		friend struct VansTests::VansPunctualShadowFrameAccess;
		// 只消费 VansRenderFrameBuilder 已校验、由 submission 接管的快照。
		void PreparePublishedFrame(VansRenderSceneFrameSnapshot& snapshot, std::uint64_t frameIndex);
		void UpdateCasterState(const std::vector<VansRenderShadowCasterInput>& casters);
		void BuildCasterLists(
			const std::vector<VansRenderShadowCasterInput>& casters,
			std::vector<VansPunctualShadowRenderJob>& jobs);
		void ResolveLightMetaIndices(
			const std::vector<VansPunctualShadowLightInput>& inputs,
			VansRenderLightFrameData& lightFrame) const;
		void PublishDebugSnapshot();

		VansPunctualShadowManager m_Manager;
		VansRenderBoundsIndex m_CasterBoundsIndex;
		std::vector<VansRenderBoundsIndex::Entry> m_CasterBoundsEntries;
		std::vector<std::uint32_t> m_CasterCandidates;
		struct CasterHistory
		{
			VansRenderShadowCasterInput input;
			std::uint64_t seenGeneration = 0;
		};
		VansRenderProxyLookup<CasterHistory> m_Casters;
		std::uint64_t m_CasterGeneration = 0;
		std::uint64_t m_SceneEpoch = 0;
		bool m_HasSceneEpoch = false;

		std::atomic_bool m_DebugPreviewRequested{ false };
		std::uint32_t m_DebugPreviewHeartbeat = 0;
		bool m_DebugPreviewForceRefresh = true;
		mutable std::mutex m_DebugSnapshotMutex;
		VansPunctualShadowDebugSnapshot m_PublishedDebugSnapshot;
		std::uint32_t m_PublishedTotalAtlasPages = 0;
	};
}
