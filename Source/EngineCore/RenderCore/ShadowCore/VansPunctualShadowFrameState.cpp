#include "VansPunctualShadowFrameState.h"

#include "../VansRenderBounds.h"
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

void VansGraphics::VansPunctualShadowFrameState::PreparePublishedFrame(
	VansRenderSceneFrameSnapshot& snapshot,
	std::uint64_t frameIndex,
    const VansShadowCasterStore& casters,
    const std::vector<std::uint64_t>& changedMaterialIdentities)
{
	VANS_PROFILE_SCOPE("Shadow::PrepareFrame", Vans::ProfileCategory::RenderPrepare);

	if (!m_HasSceneEpoch || m_SceneEpoch != snapshot.sceneEpoch)
	{
		m_Manager.Reset();
        m_PendingLightMaterials.clear();
        m_JobMaterialIdentities.clear();
        m_ResidentLightMaterials.clear();
        m_MaterialResidentLights.clear();
		m_CasterCandidates.clear();
		m_SceneEpoch = snapshot.sceneEpoch;
		m_HasSceneEpoch = true;
        // 场景切换只撤销旧发布；正在读取的不可变借用仍可安全退役。
        std::lock_guard<std::mutex> lock(m_DebugSnapshotMutex);
        m_PublishedDebugSnapshot.reset();
	}

    m_PendingLightMaterials.clear();
	if (!snapshot.sceneReady)
	{
		snapshot.punctualShadowJobs.clear();
		snapshot.features.hasPunctualShadowJobs = false;
		return;
	}

	ApplyCasterChanges(casters);
    InvalidateMaterialContents(changedMaterialIdentities,casters);
	m_Manager.PrepareFrame(
		snapshot.punctualShadow.camera,
		snapshot.punctualShadow.lights,
		frameIndex);
	ResolveLightMetaIndices(snapshot.punctualShadow.lights, snapshot.light);
	snapshot.punctualShadowJobs = m_Manager.GetRenderJobs();
	BuildCasterLists(casters, snapshot.punctualShadowJobs);
	snapshot.features.hasPunctualShadowJobs = !snapshot.punctualShadowJobs.empty();
    PublishRequestedDebugSnapshot();
}

void VansGraphics::VansPunctualShadowFrameState::InvalidateResidentMaterialContents(
    std::uint64_t materialIdentity)
{
    if (const auto found = m_MaterialResidentLights.find(materialIdentity); found != m_MaterialResidentLights.end())
        for (const auto lightId : found->second)
            m_Manager.InvalidateLightContents(lightId);
}

void VansGraphics::VansPunctualShadowFrameState::InvalidateMaterialContents(
    const std::vector<std::uint64_t>& materialIdentities,const VansShadowCasterStore& casters)
{
    bool unbounded = false;
    for (const auto identity : materialIdentities)
    {
        // The resident image can still contain this material at an old caster position.
        InvalidateResidentMaterialContents(identity);
        for(const auto proxy:casters.MaterialCasters(identity))
        {
            const auto& input=*casters.FindCaster(proxy);
            if(!input.hasBounds){unbounded=true;continue;}
            const auto bounds=ToShadowAABB(input.bounds.aabb);
            m_Manager.InvalidateCastersInBounds(bounds,bounds,VansShadowDirty_ResourceContents);
        }
    }
    if (unbounded) m_Manager.InvalidateAllCasters(VansShadowDirty_ResourceContents);
}

void VansGraphics::VansPunctualShadowFrameState::ApplyCasterChanges(const VansShadowCasterStore& casters)
{
    bool global=false;
    for(const auto& change:casters.Changes())
    {
        const auto kinds=change.kinds;const auto& before=change.before;const auto& after=change.after;
        if(kinds&VansCasterRemoved)
        {
            if(before.hasBounds)m_Manager.InvalidateCastersInBounds(ToShadowAABB(before.bounds.aabb),{},VansShadowDirty_CasterGeometry);
            else global=true;
            continue;
        }
        const bool added=(kinds&VansCasterAdded)!=0;
        if(!added && (kinds&VansCasterMaterial))InvalidateResidentMaterialContents(before.materialIdentity);
        if(!after.hasBounds || (!added && !before.hasBounds)){global=true;continue;}
        const auto next=ToShadowAABB(after.bounds.aabb);
        if(added)m_Manager.InvalidateCastersInBounds({},next,VansShadowDirty_CasterGeometry);
        else if(kinds&(VansCasterContent|VansCasterMaterial))
            m_Manager.InvalidateCastersInBounds(ToShadowAABB(before.bounds.aabb),next,
                kinds&VansCasterMaterial?VansShadowDirty_ResourceContents:VansShadowDirty_CasterGeometry);
        else if(after.dynamic || (kinds&(VansCasterBounds|VansCasterPose)))
            m_Manager.InvalidateCastersInBounds(ToShadowAABB(before.bounds.aabb),next,
                after.dynamic?VansShadowDirty_DynamicCaster:VansShadowDirty_CasterTransform);
        else if(kinds&VansCasterMask)m_Manager.InvalidateCastersInBounds(next,next,VansShadowDirty_CasterMaterial);
    }
    if(global)m_Manager.InvalidateAllCasters(VansShadowDirty_CasterGeometry);
}

void VansGraphics::VansPunctualShadowFrameState::BuildCasterLists(
    const VansShadowCasterStore& casters,
    std::vector<VansPunctualShadowRenderJob>& jobs)
{
    VANS_PROFILE_SCOPE("Shadow::SelectJobCandidates", Vans::ProfileCategory::RenderPrepare);
    m_PendingLightMaterials.clear();
    if (jobs.empty()) return;
    m_JobMaterialIdentities.resize(jobs.size());
    const auto buildRange = [&](std::size_t begin, std::size_t end,
        std::vector<std::uint32_t>& candidates)
    {
        for (std::size_t i = begin; i < end; ++i)
        {
            auto& job = jobs[i];
            auto& materials = m_JobMaterialIdentities[i];
            casters.Query(job.worldToShadow, job.shadowCasterMask, candidates);
            job.casterHandles.clear(); job.casterHandles.reserve(candidates.size());
            materials.clear(); materials.reserve(candidates.size());
            for (const std::uint32_t casterIndex : candidates)
            {
                const auto& caster = casters.CasterAt(casterIndex);
                job.casterHandles.push_back(caster.proxy);
                if (caster.materialIdentity != 0) materials.push_back(caster.materialIdentity);
            }
        }
    };
    if (jobs.size() < 8 || !Vans::VansJobSystem::Get().IsRunning())
        buildRange(0, jobs.size(), m_CasterCandidates);
    else
    {
        // Index/casters are immutable; tasks write separate jobs and scratch rows.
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
        if (group->HasErrors()) throw std::runtime_error(group->GetError());
    }
    // Collect only the already selected job candidates, never the full caster table.
    for (std::size_t index = 0; index < jobs.size(); ++index)
    {
        const auto& job = jobs[index];
        auto [position, inserted] = m_PendingLightMaterials.try_emplace(job.stableLightId);
        auto& pending = position->second;
        if (inserted)
        {
            pending.atomicGroupId = job.atomicGroupId;
            pending.requiredFaceMask = job.lightType == VansPunctualShadowLightType::Point ? 0x3fu : 1u;
            pending.rendersPendingAllocation = job.rendersPendingAllocation;
        }
        pending.sameAtomicGroup = pending.sameAtomicGroup && pending.atomicGroupId == job.atomicGroupId;
        pending.faceMask |= static_cast<std::uint8_t>(1u << job.faceIndex);
        const auto& materials = m_JobMaterialIdentities[index];
        pending.identities.insert(pending.identities.end(), materials.begin(), materials.end());
    }
    for (auto& entry : m_PendingLightMaterials)
    {
        auto& identities = entry.second.identities;
        std::sort(identities.begin(), identities.end());
        identities.erase(std::unique(identities.begin(), identities.end()), identities.end());
    }
}

void VansGraphics::VansPunctualShadowFrameState::CommitSubmittedMaterialDependencies()
{
    for (auto& [lightId, pending] : m_PendingLightMaterials)
    {
        const bool replacesGroup = pending.faceMask == pending.requiredFaceMask &&
            (pending.requiredFaceMask == 1u || (pending.sameAtomicGroup && pending.atomicGroupId != 0));
        // A partial pending allocation was rendered but has not become the resident image.
        if (pending.rendersPendingAllocation && !replacesGroup) continue;
        auto& previous = m_ResidentLightMaterials[lightId];
        auto& next = pending.identities;
        if (!replacesGroup)
        {
            // Untouched point faces still contain the old image. Keep their dependencies
            // until one complete accepted six-face group provides a replacement proof.
            next.insert(next.end(), previous.begin(), previous.end());
            std::sort(next.begin(), next.end());
            next.erase(std::unique(next.begin(), next.end()), next.end());
        }
        for (const auto identity : previous)
            if (!std::binary_search(next.begin(), next.end(), identity))
            {
                auto reverse = m_MaterialResidentLights.find(identity);
                auto& lights = reverse->second;
                lights.erase(std::remove(lights.begin(), lights.end(), lightId), lights.end());
                if (lights.empty()) m_MaterialResidentLights.erase(reverse);
            }
        for (const auto identity : next)
            if (!std::binary_search(previous.begin(), previous.end(), identity))
                m_MaterialResidentLights[identity].push_back(lightId);
        previous = std::move(next);
    }
    m_PendingLightMaterials.clear();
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
    CommitSubmittedMaterialDependencies();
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

void VansGraphics::VansPunctualShadowFrameState::PublishRequestedDebugSnapshot()
{
    if(!m_DebugSnapshotRequested.exchange(false,std::memory_order_acq_rel))return;
    VANS_PROFILE_SCOPE("Shadow::PublishDebugSnapshot",Vans::ProfileCategory::RenderPrepare);
    auto snapshot=std::make_shared<const VansPunctualShadowDebugSnapshot>(m_Manager.CaptureDebugSnapshot());
	std::lock_guard<std::mutex> lock(m_DebugSnapshotMutex);
	m_PublishedDebugSnapshot = std::move(snapshot);
}

std::shared_ptr<const VansGraphics::VansPunctualShadowDebugSnapshot>
VansGraphics::VansPunctualShadowFrameState::RequestDebugSnapshot() const
{
    m_DebugSnapshotRequested.store(true,std::memory_order_release);
	std::lock_guard<std::mutex> lock(m_DebugSnapshotMutex);
	return m_PublishedDebugSnapshot;
}
