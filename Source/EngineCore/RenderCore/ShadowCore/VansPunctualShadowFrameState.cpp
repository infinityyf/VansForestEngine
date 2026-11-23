#include "VansPunctualShadowFrameState.h"

#include "../VansRenderBounds.h"
#include "../GeometryCore/VansRenderBoundsIndex.h"
#include "../../Util/VansProfiler.h"
#include "../../Util/VansJobSystem.h"

#include <algorithm>
#include <stdexcept>

namespace
{
	VansGraphics::VansShadowAABB ToShadowAABB(
		const VansGraphics::VansRenderAABB& bounds)
	{
		VansGraphics::VansShadowAABB result;
		result.min = bounds.min;
		result.max = bounds.max;
		return result;
	}
}

VansGraphics::VansPunctualShadowFrameState::VansPunctualShadowFrameState()
{
	PublishDebugSnapshot();
}

void VansGraphics::VansPunctualShadowFrameState::PreparePublishedFrame(
	VansRenderSceneFrameSnapshot& snapshot,
	std::uint64_t frameIndex)
{
	VANS_PROFILE_SCOPE("Shadow::PrepareFrame", Vans::ProfileCategory::RenderPrepare);

	if (!m_HasSceneEpoch || m_SceneEpoch != snapshot.sceneEpoch)
	{
		m_Manager.Reset();
		m_Casters.Clear();
		m_CasterGeneration = 0;
		m_CasterBoundsIndex.Build({});
		m_CasterBoundsEntries.clear();
		m_CasterCandidates.clear();
		m_SceneEpoch = snapshot.sceneEpoch;
		m_HasSceneEpoch = true;
	}

	if (!snapshot.sceneReady)
	{
		snapshot.punctualShadowJobs.clear();
		snapshot.features.hasPunctualShadowJobs = false;
		PublishDebugSnapshot();
		return;
	}

	UpdateCasterState(snapshot.shadowCasters);
	m_Manager.PrepareFrame(
		snapshot.punctualShadow.camera,
		snapshot.punctualShadow.lights,
		frameIndex);
	ResolveLightMetaIndices(snapshot.punctualShadow.lights, snapshot.light);
	snapshot.punctualShadowJobs = m_Manager.GetRenderJobs();
	BuildCasterLists(snapshot.shadowCasters, snapshot.punctualShadowJobs);
	snapshot.features.hasPunctualShadowJobs = !snapshot.punctualShadowJobs.empty();
	PublishDebugSnapshot();
}

void VansGraphics::VansPunctualShadowFrameState::UpdateCasterState(
	const std::vector<VansRenderShadowCasterInput>& casters)
{
	if (++m_CasterGeneration == 0)
	{
		m_Casters.VisitValues([](auto& previous) { previous.seenGeneration = 0; });
		m_CasterGeneration = 1;
	}
	bool requiresGlobalInvalidation = false;

	for (const VansRenderShadowCasterInput& caster : casters)
	{
		auto insertion = m_Casters.TryEmplace(caster.proxy);
		auto& history = *insertion.first;
		if (!caster.hasBounds || (!insertion.second && !history.input.hasBounds))
		{
			// An older unbounded caster could have written into any resident view.
			requiresGlobalInvalidation = true;
		}
		else if (insertion.second)
		{
			m_Manager.InvalidateCastersInBounds(
				{}, ToShadowAABB(caster.bounds.aabb), VansShadowDirty_CasterGeometry);
		}
		else if (caster.dynamic || RenderBoundsChanged(history.input.bounds, caster.bounds))
		{
			m_Manager.InvalidateCastersInBounds(
				ToShadowAABB(history.input.bounds.aabb),
				ToShadowAABB(caster.bounds.aabb),
				caster.dynamic ? VansShadowDirty_DynamicCaster : VansShadowDirty_CasterTransform);
		}
		else if (history.input.shadowCasterMask != caster.shadowCasterMask)
		{
			const VansShadowAABB bounds = ToShadowAABB(caster.bounds.aabb);
			m_Manager.InvalidateCastersInBounds(
				bounds, bounds, VansShadowDirty_CasterMaterial);
		}
		history.input = caster;
		history.seenGeneration = m_CasterGeneration;
	}

	m_Casters.EraseIf([&](VansRenderProxyHandle, const CasterHistory& previous) {
		if (previous.seenGeneration == m_CasterGeneration) return false;
		const auto& removed = previous.input;
		if (removed.hasBounds)
			m_Manager.InvalidateCastersInBounds(
				ToShadowAABB(removed.bounds.aabb), {}, VansShadowDirty_CasterGeometry);
		else
			requiresGlobalInvalidation = true;
		return true;
	});
	if (requiresGlobalInvalidation)
		m_Manager.InvalidateAllCasters(VansShadowDirty_CasterGeometry);
}

void VansGraphics::VansPunctualShadowFrameState::BuildCasterLists(
	const std::vector<VansRenderShadowCasterInput>& casters,
	std::vector<VansPunctualShadowRenderJob>& jobs)
{
	VANS_PROFILE_SCOPE("Shadow::SelectJobCandidates", Vans::ProfileCategory::RenderPrepare);
	if (jobs.empty())
		return;
	m_CasterBoundsEntries.clear();
	m_CasterBoundsEntries.reserve(casters.size());
	for (std::uint32_t i = 0; i < casters.size(); ++i)
		m_CasterBoundsEntries.push_back({ i, casters[i].bounds, casters[i].hasBounds,
			casters[i].shadowCasterMask });
	{
		VANS_PROFILE_SCOPE("Shadow::UpdateBoundsIndex", Vans::ProfileCategory::RenderPrepare);
		m_CasterBoundsIndex.Update(m_CasterBoundsEntries);
	}
	const auto buildRange = [&](std::size_t begin, std::size_t end,
		std::vector<std::uint32_t>& candidates)
	{
		for (std::size_t i = begin; i < end; ++i)
		{
			auto& job = jobs[i];
			m_CasterBoundsIndex.QueryClipFrustum(job.worldToShadow, job.shadowCasterMask, candidates);
			job.casterHandles.clear();
			job.casterHandles.reserve(candidates.size());
			for (std::uint32_t casterIndex : candidates)
				job.casterHandles.push_back(casters[casterIndex].proxy);
		}
	};
	if (jobs.size() < 8 || !Vans::VansJobSystem::Get().IsRunning())
	{
		buildRange(0, jobs.size(), m_CasterCandidates);
		return;
	}
	// 索引先完整更新；各任务只读索引和 caster，写互不重叠的 job。
	// 每个视图仍保留原查询和 source 顺序，汇合后才允许发布本帧结果。
	constexpr std::size_t taskCount = 4;
	std::vector<Vans::VansJobSystem::Job> tasks;
	tasks.reserve(taskCount);
	for (std::size_t task = 0; task < taskCount; ++task)
	{
		const auto begin = jobs.size() * task / taskCount;
		const auto end = jobs.size() * (task + 1) / taskCount;
		tasks.emplace_back([&, begin, end] {
			std::vector<std::uint32_t> candidates;
			buildRange(begin, end, candidates);
		});
	}
	const auto group = Vans::VansJobSystem::Get().QueueJobGroup(tasks);
	group->Wait();
	if (group->HasErrors())
		throw std::runtime_error(group->GetError());
}

void VansGraphics::VansPunctualShadowFrameState::ResolveLightMetaIndices(
	const std::vector<VansPunctualShadowLightInput>& inputs,
	VansRenderLightFrameData& lightFrame) const
{
	for (VansPointLight& light : lightFrame.pointLights)
		light.m_ShadowMetaIndex = VANS_INVALID_SHADOW_INDEX;
	for (VansSpotLight& light : lightFrame.spotLights)
		light.m_ShadowMetaIndex = VANS_INVALID_SHADOW_INDEX;
	for (VansRectLightGPU& light : lightFrame.rectLights)
		light.m_ShadowMetaIndex = VANS_INVALID_SHADOW_INDEX;

	for (const VansPunctualShadowLightInput& input : inputs)
	{
		const std::uint32_t metaIndex = m_Manager.GetShadowMetaIndex(input.stableLightId);
		switch (input.type)
		{
		case VansPunctualShadowLightType::Point:
			lightFrame.pointLights[input.gpuLightIndex].m_ShadowMetaIndex = metaIndex;
			break;
		case VansPunctualShadowLightType::Spot:
			lightFrame.spotLights[input.gpuLightIndex].m_ShadowMetaIndex = metaIndex;
			break;
		case VansPunctualShadowLightType::Rect:
			lightFrame.rectLights[input.gpuLightIndex].m_ShadowMetaIndex = metaIndex;
			break;
		}
	}
}

void VansGraphics::VansPunctualShadowFrameState::NotifyRenderJobsSubmitted()
{
	m_Manager.NotifyRenderJobsSubmitted();
	PublishDebugSnapshot();
}

void VansGraphics::VansPunctualShadowFrameState::RequestDebugPreview()
{
	m_DebugPreviewRequested.store(true, std::memory_order_release);
}

bool VansGraphics::VansPunctualShadowFrameState::ConsumeDebugPreviewRefreshRequest()
{
	if (m_DebugPreviewRequested.exchange(false, std::memory_order_acq_rel))
	{
		if (m_DebugPreviewHeartbeat == 0)
			m_DebugPreviewForceRefresh = true;
		m_DebugPreviewHeartbeat = 3;
	}
	if (m_DebugPreviewHeartbeat == 0)
		return false;

	const bool shouldRefresh =
		m_DebugPreviewForceRefresh || m_Manager.GetStatistics().renderedViews > 0;
	m_DebugPreviewForceRefresh = false;
	--m_DebugPreviewHeartbeat;
	return shouldRefresh;
}

void VansGraphics::VansPunctualShadowFrameState::PublishDebugSnapshot()
{
	VansPunctualShadowDebugSnapshot snapshot = m_Manager.CaptureDebugSnapshot();
	const std::uint32_t totalPages = m_Manager.GetTotalAtlasPages();
	std::lock_guard<std::mutex> lock(m_DebugSnapshotMutex);
	m_PublishedDebugSnapshot = std::move(snapshot);
	m_PublishedTotalAtlasPages = totalPages;
}

VansGraphics::VansPunctualShadowDebugSnapshot
VansGraphics::VansPunctualShadowFrameState::CaptureDebugSnapshot() const
{
	std::lock_guard<std::mutex> lock(m_DebugSnapshotMutex);
	return m_PublishedDebugSnapshot;
}

std::uint32_t VansGraphics::VansPunctualShadowFrameState::GetTotalAtlasPages() const
{
	std::lock_guard<std::mutex> lock(m_DebugSnapshotMutex);
	return m_PublishedTotalAtlasPages;
}
