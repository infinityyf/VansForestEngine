#include "VansPunctualShadowFrameState.h"

#include "../VansRenderBounds.h"
#include "../GeometryCore/VansRenderBoundsIndex.h"
#include "../../Util/VansProfiler.h"

#include <algorithm>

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

bool VansGraphics::VansPunctualShadowFrameState::ValidateFrameInput(
	const VansRenderSceneFrameSnapshot& snapshot)
{
	if (!snapshot.sceneReady)
		return true;
	if (!snapshot.light.IsComplete() || !snapshot.punctualShadow.IsComplete())
		return false;

	m_InputLightIds.clear();
	m_InputLightIds.reserve(snapshot.punctualShadow.lights.size());
	for (const VansPunctualShadowLightInput& input : snapshot.punctualShadow.lights)
	{
		if (input.stableLightId == 0)
			return false;
		m_InputLightIds.push_back(input.stableLightId);
		switch (input.type)
		{
		case VansPunctualShadowLightType::Point:
			if (input.gpuLightIndex >= snapshot.light.pointLights.size()) return false;
			break;
		case VansPunctualShadowLightType::Spot:
			if (input.gpuLightIndex >= snapshot.light.spotLights.size()) return false;
			break;
		case VansPunctualShadowLightType::Rect:
			if (input.gpuLightIndex >= snapshot.light.rectLights.size()) return false;
			break;
		default:
			return false;
		}
	}

	std::sort(m_InputLightIds.begin(), m_InputLightIds.end());
	if (std::adjacent_find(m_InputLightIds.begin(), m_InputLightIds.end()) != m_InputLightIds.end())
		return false;
	m_InputCasterIds.clear();
	m_InputCasterIds.reserve(snapshot.shadowCasters.size());
	for (const VansRenderShadowCasterInput& caster : snapshot.shadowCasters)
	{
		if (!caster.proxy.IsValid()) return false;
		m_InputCasterIds.push_back(MakeRenderProxyStableId(caster.proxy));
	}
	std::sort(m_InputCasterIds.begin(), m_InputCasterIds.end());
	if (std::adjacent_find(m_InputCasterIds.begin(), m_InputCasterIds.end()) != m_InputCasterIds.end())
		return false;
	return true;
}

bool VansGraphics::VansPunctualShadowFrameState::PrepareFrame(
	VansRenderSceneFrameSnapshot& snapshot,
	std::uint64_t frameIndex)
{
	VANS_PROFILE_SCOPE("Shadow::PrepareFrame", Vans::ProfileCategory::RenderPrepare);
	if (!ValidateFrameInput(snapshot))
		return false;

	if (!m_HasSceneEpoch || m_SceneEpoch != snapshot.sceneEpoch)
	{
		m_Manager.Reset();
		m_Casters.clear();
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
		return true;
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
	return true;
}

void VansGraphics::VansPunctualShadowFrameState::UpdateCasterState(
	const std::vector<VansRenderShadowCasterInput>& casters)
{
	if (++m_CasterGeneration == 0)
	{
		for (auto& previous : m_Casters) previous.second.seenGeneration = 0;
		m_CasterGeneration = 1;
	}
	bool requiresGlobalInvalidation = false;

	for (const VansRenderShadowCasterInput& caster : casters)
	{
		auto insertion = m_Casters.try_emplace(caster.proxy);
		auto& history = insertion.first->second;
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

	for (auto previous = m_Casters.begin(); previous != m_Casters.end();)
	{
		if (previous->second.seenGeneration == m_CasterGeneration)
		{
			++previous;
			continue;
		}
		const auto& removed = previous->second.input;
		if (removed.hasBounds)
			m_Manager.InvalidateCastersInBounds(
				ToShadowAABB(removed.bounds.aabb), {}, VansShadowDirty_CasterGeometry);
		else
			requiresGlobalInvalidation = true;
		previous = m_Casters.erase(previous);
	}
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
	for (VansPunctualShadowRenderJob& job : jobs)
	{
		m_CasterBoundsIndex.QueryClipFrustum(job.worldToShadow, job.shadowCasterMask, m_CasterCandidates);
		job.casterHandles.clear();
		job.casterHandles.reserve(m_CasterCandidates.size());
		for (std::uint32_t casterIndex : m_CasterCandidates)
		{
			job.casterHandles.push_back(casters[casterIndex].proxy);
		}
	}
}

void VansGraphics::VansPunctualShadowFrameState::ResolveLightMetaIndices(
	const std::vector<VansPunctualShadowLightInput>& inputs,
	VansRenderLightFrameData& lightFrame) const
{
	for (VansPointLight& light : lightFrame.pointLights)
		light.m_ShadowMetaIndex = VANS_INVALID_SHADOW_INDEX;
	for (VansSpotLight& light : lightFrame.spotLights)
		light.m_ShadowMetaIndex = VANS_INVALID_SHADOW_INDEX;
	for (VansRectLight& light : lightFrame.rectLights)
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
