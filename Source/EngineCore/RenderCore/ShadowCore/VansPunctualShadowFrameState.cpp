#include "VansPunctualShadowFrameState.h"

#include "../VansRenderBounds.h"
#include "../../Util/VansProfiler.h"
#include "../../Util/VansJobSystem.h"

#include <algorithm>
#include <stdexcept>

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
        m_JobMaterialIdentities.clear();
        m_ResidentLightMaterials.clear();
        m_MaterialResidentLights.clear();
		m_CasterCandidates.clear();
        m_SubmittedDrawBounds.clear();
		m_SceneEpoch = snapshot.sceneEpoch;
		m_HasSceneEpoch = true;
        // 场景切换只撤销旧发布；正在读取的不可变借用仍可安全退役。
        std::lock_guard<std::mutex> lock(m_DebugSnapshotMutex);
        m_PublishedDebugSnapshot.reset();
	}

	if (!snapshot.sceneReady)
	{
        m_JobMaterialIdentities.clear();
		snapshot.punctualShadowJobs.clear();
		snapshot.features.hasPunctualShadowJobs = false;
		return;
	}

    // 临时实例流每帧重建。相交光源的旧内容不能沿用动态投影的错峰帧，
    // 否则一次提交可能在本帧缺席，或在停交首帧仍有残影。
    m_PendingDrawBounds.clear();
    for (const auto& draw : snapshot.frameDraws.meshes)
        if (draw.punctual) m_PendingDrawBounds.push_back(draw.bounds.aabb);
    for (const auto& bounds : m_SubmittedDrawBounds)
        m_Manager.InvalidateCastersInBounds(bounds, {}, VansShadowDirty_ResourceContents);
    for (const auto& bounds : m_PendingDrawBounds)
        m_Manager.InvalidateCastersInBounds({}, bounds, VansShadowDirty_ResourceContents);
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
        for (const auto& [lightId, mask] : found->second)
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
            m_Manager.InvalidateCastersInBounds(input.bounds.aabb,{},VansShadowDirty_ResourceContents);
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
            if(before.hasBounds)m_Manager.InvalidateCastersInBounds(before.bounds.aabb,{},VansShadowDirty_CasterGeometry);
            else global=true;
            continue;
        }
        const bool added=(kinds&VansCasterAdded)!=0;
        if(!added && (kinds&VansCasterMaterial))InvalidateResidentMaterialContents(before.materialIdentity);
        if(!after.hasBounds || (!added && !before.hasBounds)){global=true;continue;}
        const auto& next=after.bounds.aabb;
        if(added)m_Manager.InvalidateCastersInBounds({},next,VansShadowDirty_CasterGeometry);
        else if(kinds&(VansCasterContent|VansCasterMaterial))
            m_Manager.InvalidateCastersInBounds(before.bounds.aabb,next,
                kinds&VansCasterMaterial?VansShadowDirty_ResourceContents:VansShadowDirty_CasterGeometry);
        else if(after.dynamic || (kinds&(VansCasterBounds|VansCasterPose)))
            m_Manager.InvalidateCastersInBounds(before.bounds.aabb,next,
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
    m_JobMaterialIdentities.resize(jobs.size());
    if (jobs.empty()) return;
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
            std::sort(materials.begin(), materials.end());
            materials.erase(std::unique(materials.begin(), materials.end()), materials.end());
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
}

void VansGraphics::VansPunctualShadowFrameState::NotifyRenderJobsSubmitted()
{
    const auto& jobs = m_Manager.GetRenderJobs();
    if (jobs.size() != m_JobMaterialIdentities.size()) return;
    m_SubmittedDrawBounds.swap(m_PendingDrawBounds);
    m_Manager.NotifyRenderJobsSubmitted();
    // The manager emits each allocation in face order. A pending group cut short
    // by view capacity does not replace any of the submitted faces.
    for (std::size_t first = 0, end; first < jobs.size(); first = end)
    {
        const auto& job = jobs[first];
        const auto id = job.stableLightId;
        end = first + 1;
        while (end < jobs.size() && jobs[end].stableLightId == id) ++end;
        const bool spot = job.lightType == VansPunctualShadowLightType::Spot;
        if (job.rendersPendingAllocation && end - first != (spot ? 1u : 6u)) continue;

        auto& faces = m_ResidentLightMaterials[id];
        const auto replace = [&](unsigned face, const Materials& next)
        {
            auto& previous = faces[face];
            if (previous == next) return;
            const auto bit = static_cast<std::uint8_t>(1u << face);
            for (const auto identity : previous)
            {
                auto reverse = m_MaterialResidentLights.find(identity);
                auto& lights = reverse->second;
                if (!(lights.at(id) &= ~bit)) lights.erase(id);
                if (lights.empty()) m_MaterialResidentLights.erase(reverse);
            }
            for (const auto identity : next) m_MaterialResidentLights[identity][id] |= bit;
            previous = next;
        };
        for (auto i = first; i < end; ++i) replace(jobs[i].faceIndex, m_JobMaterialIdentities[i]);
        if (spot && job.rendersPendingAllocation)
            for (unsigned face = 1; face < faces.size(); ++face) replace(face, {});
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
