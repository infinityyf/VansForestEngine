#include "../../SceneRuntime/Transform/VansTransformStore.h"
#include "../VansScene.h"
#include "../../AnimationCore/VansAnimationNode.h"
#include "VansAnimationWorldQueryBatch.h"
#include "../../SceneRuntime/Animation/VansAnimationTargetResolver.h"
#include "../../SceneRuntime/VansRuntimeWorld.h"
#include "../../SceneRuntime/VansRuntimeComponentTypes.h"
#include "../../Util/VansJobSystem.h"
#include <algorithm>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

namespace VansGraphics
{
std::uint32_t VansScene::FindAnimationTargetTransform(const std::string& entityGuid) const
{
	if (!m_RuntimeWorld) return UINT32_MAX;
	const auto entity = m_RuntimeWorld->Entities().FindByGuid(entityGuid);
	const auto component = m_RuntimeWorld->FindComponentOwnedBy(entity, Vans::VansRuntimeComponentType_Transform);
	const auto* storage = m_RuntimeWorld->FindStorage<Vans::VansRuntimeTransformComponent>(
		Vans::VansRuntimeComponentType_Transform);
	const auto* transform = storage ? storage->Get(component) : nullptr;
	return transform ? transform->transformStoreId : UINT32_MAX;
}

std::vector<VansAnimationNode*> VansScene::GetAnimationTargetDependencies(const VansAnimationNode& node) const
{
	std::vector<VansAnimationNode*> dependencies;
	auto visit = [&](std::uint32_t transform)
	{
		std::unordered_set<std::uint32_t> visited;
		while (transform != UINT32_MAX && visited.insert(transform).second)
		{
			const auto* link = m_TransformGraph.GetLink(transform);
			if (!link) break;
			if (link->usesAnchor)
			{
				auto* dependency = m_SkeletonAnchorRegistry.FindAnimationNode(link->anchor);
				if (dependency && dependency != &node &&
					std::find(dependencies.begin(), dependencies.end(), dependency) == dependencies.end())
					dependencies.push_back(dependency);
			}
			transform = link->parentTransformId;
		}
	};
	visit(node.GetTransformID());
	for (const auto& binding : node.GetTargetBindings()) visit(FindAnimationTargetTransform(binding.targetEntityGuid));
	return dependencies;
}

void VansScene::ResolveAnimationTargetBindings(VansAnimationNode& node)
{
	auto* controller = node.GetController();
	if (!controller) return;
	auto input = controller->GetAnimationExternalInput();
	input.targets.clear();
	input.targets.reserve(node.GetTargetBindings().size());
	for (const auto& binding : node.GetTargetBindings())
	{
		VansResolvedAnimationTarget target;
		target.id = binding.id;
		const auto transform = FindAnimationTargetTransform(binding.targetEntityGuid);
		if (transform == UINT32_MAX) target.diagnostic = "Target entity or Transform is missing: " + binding.targetEntityGuid;
		else Vans::VansAnimationTargetResolver::Resolve(m_TransformGraph, transform,
			[&](const Vans::VansTransformGraphLink& link, Vans::VansAnimationTargetAnchor& anchor)
			{
				auto* source = m_SkeletonAnchorRegistry.FindAnimationNode(link.anchor);
				if (!source) return false;
				anchor.sameSkeleton = source == &node;
				const auto* rig = source->GetController() ? source->GetController()->GetAnimationRig() : nullptr;
				if (link.anchor.kind == Vans::VansTransformAnchorKind::Bone)
				{
					const auto bone = source->GetSkeleton().boneGuidToIndex.find(link.anchor.anchorGuid);
					if (bone == source->GetSkeleton().boneGuidToIndex.end()) return false;
					anchor.boneIndex = bone->second;
				}
				else
				{
					const int socket = rig ? rig->FindSocketByGuid(link.anchor.anchorGuid) : -1;
					if (socket < 0) return false;
					anchor.boneIndex = rig->sockets[socket].boneIndex;
					anchor.boneToAnchor = rig->sockets[socket].localTransform;
				}
				if (!link.anchor.poseCheckpoint.empty() && (!source->GetController() ||
					!source->GetController()->HasPoseCheckpointBone(link.anchor.poseCheckpoint, anchor.boneIndex))) return false;
				if (anchor.sameSkeleton) return true;
				std::uint64_t revision = 0;
				glm::mat4 model(1.0f);
				if (!m_SkeletonAnchorRegistry.ResolveModelSpaceTransform(link.anchor, model, revision)) return false;
				anchor.world = Vans::VansTransformStore::Read(link.parentTransformId).GetModelMatrix() * model;
				return true;
			}, target);
		input.targets.push_back(std::move(target));
	}
	controller->SetAnimationExternalInput(std::move(input));
}

VansAnimationFrameContext VansScene::CreateAnimationFrameContext(
	VansAnimationNode& node, VansAnimationEvaluationPurpose purpose, float deltaTime) const
{
	VansAnimationFrameContext context{purpose, deltaTime};
	if (node.NeedsRetargetPoseAudit())
	{
		const auto& renderNodes = GetAnimationRenderNodes(&node);
		context.retargetAuditRenderNodeCount = static_cast<int>(renderNodes.size());
		for (const auto* renderNode : renderNodes)
			if (renderNode && renderNode->IsEnabled()) ++context.retargetAuditEnabledRenderNodeCount;
	}
	return context;
}

bool VansScene::EvaluateAnimationBatch(const std::vector<VansAnimationNode*>& nodes, float deltaTime, bool gameplay)
{
    // Resolve current target identities without retaining RuntimeWorld pointers.
    // Pose values remain live; only the structural execution order is cached.
    auto& inputs = m_AnimationDependencyInputs;
    inputs.clear();
    for (const auto* node : nodes)
    {
        inputs.push_back(node->GetTransformID());
        inputs.push_back(static_cast<std::uint32_t>(node->GetTargetBindings().size()));
        for (const auto& binding : node->GetTargetBindings())
            inputs.push_back(FindAnimationTargetTransform(binding.targetEntityGuid));
    }
    auto& plan = m_AnimationEvaluationPlan;
    const auto topology = m_TransformGraph.GetTopologyRevision();
    const auto membership = m_SkeletonAnchorRegistry.GetMembershipRevision();
    if (plan.nodes != nodes || plan.transformInputs != inputs ||
        plan.topology != topology || plan.skeletonMembership != membership)
    {
        AnimationEvaluationPlan next;
        next.nodes = nodes;
        next.transformInputs = inputs;
        next.topology = topology;
        next.skeletonMembership = membership;
        std::unordered_map<VansAnimationNode*, std::size_t> indices;
        indices.reserve(nodes.size());
        for (std::size_t index = 0; index < nodes.size(); ++index) indices.emplace(nodes[index], index);
        std::vector<std::vector<std::size_t>> dependents(nodes.size());
        std::vector<std::size_t> pending(nodes.size(), 0), level;
        std::vector<bool> completed(nodes.size(), false);
        for (std::size_t index = 0; index < nodes.size(); ++index)
        {
            const auto dependencies = GetAnimationTargetDependencies(*nodes[index]);
            pending[index] = dependencies.size();
            for (auto* dependency : dependencies)
            {
                const auto source = indices.find(dependency);
                if (source != indices.end()) dependents[source->second].push_back(index);
            }
            if (pending[index] == 0) level.push_back(index);
        }
        while (!level.empty())
        {
            next.layers.push_back(std::move(level));
            level.clear();
            for (const auto index : next.layers.back())
            {
                completed[index] = true;
                for (const auto dependent : dependents[index])
                    if (--pending[dependent] == 0) level.push_back(dependent);
            }
        }
        for (std::size_t index = 0; index < nodes.size(); ++index)
            if (!completed[index]) next.unresolved.push_back(index);
        plan = std::move(next);
    }
    const auto purpose = gameplay ? VansAnimationEvaluationPurpose::Gameplay :
        VansAnimationEvaluationPurpose::EditorPreview;
    auto& jobSystem = Vans::VansJobSystem::Get();
    const bool usePoseJobs = gameplay && jobSystem.IsRunning();
    constexpr std::size_t posesPerJob = 4;
    const auto gatherQueries = [&](VansAnimationNode& node)
    {
        node.GatherAnimationWorldQueries();
        const auto& queries = node.GetAnimationWorldQueries();
        m_AnimationWorldQueryRequests.insert(m_AnimationWorldQueryRequests.end(), queries.begin(), queries.end());
    };
    const auto prepareSerial = [&](VansAnimationNode& node)
    {
        ResolveAnimationTargetBindings(node);
        const auto transform = node.GetTransformID();
        const auto before = Vans::VansTransformStore::GetValueRevision(transform);
        node.PrepareAnimationFrame(CreateAnimationFrameContext(node, purpose, deltaTime));
        // Animation owns root motion; import that authored world delta before
        // resolving the parent link, otherwise Resolve restores the old local root.
        if (Vans::VansTransformStore::GetValueRevision(transform) != before)
            m_TransformGraph.MarkWorldDirty(transform);
        gatherQueries(node);
    };
    struct PoseWork
    {
        VansAnimationNode* node;
        glm::mat4 ownerWorld;
    };
    std::vector<PoseWork> poseWork;
    std::vector<Vans::VansJobSystem::Job> jobs;
    for (std::size_t layer = 0; layer < plan.layers.size(); ++layer)
    {
        m_AnimationWorldQueryRequests.clear();
        m_AnimationWorldQueryResults.clear();
        const auto& indices = plan.layers[layer];
        for (std::size_t first = 0; first < indices.size();)
        {
            std::size_t last = first;
            if (usePoseJobs)
                while (last < indices.size() && nodes[indices[last]]->CanPreparePoseInWorker())
                    ++last;

            // Keep serial nodes in their original order. Within this range the plan
            // has no pose dependencies and the nodes cannot modify scene transforms.
            if (last - first <= posesPerJob)
            {
                last = (std::max)(last, first + 1);
                for (; first < last; ++first)
                    prepareSerial(*nodes[indices[first]]);
                continue;
            }

            poseWork.clear();
            for (; first < last; ++first)
            {
                auto* node = nodes[indices[first]];
                ResolveAnimationTargetBindings(*node);
                poseWork.push_back({node, Vans::VansTransformStore::Read(node->GetTransformID()).GetModelMatrix()});
            }
            jobs.clear();
            for (std::size_t begin = 0; begin < poseWork.size(); begin += posesPerJob)
            {
                const auto end = (std::min)(begin + posesPerJob, poseWork.size());
                jobs.emplace_back([&poseWork, begin, end, deltaTime]
                {
                    VANS_PROFILE_SCOPE("Animation::PreparePoseJob", Vans::ProfileCategory::Animation);
                    for (std::size_t i = begin; i < end; ++i)
                        poseWork[i].node->PreparePoseInWorker(deltaTime, poseWork[i].ownerWorld);
                });
            }
            const auto group = jobSystem.QueueJobGroup(jobs);
            group->Wait();
            if (group->HasErrors())
                throw std::runtime_error(group->GetError());
            for (const auto& work : poseWork)
                gatherQueries(*work.node);
        }
        VansAnimationWorldQueryBatch::Execute(m_AnimationWorldQueryRequests, m_AnimationWorldQueryResults);
        for (const auto index : plan.layers[layer])
        {
            auto* node = nodes[index];
            node->ResolveAnimationWorldQueries(m_AnimationWorldQueryResults);
            if (gameplay) ApplyRagdollPose(*node);
        }
        if (layer + 1 < plan.layers.size() || !plan.unresolved.empty()) m_TransformGraph.Resolve();
    }
    if (!plan.unresolved.empty())
    {
			for (const auto index : plan.unresolved)
			{
				auto* node = nodes[index];
				if (!node->GetController()) continue;
				auto input = node->GetController()->GetAnimationExternalInput();
				input.targets.clear();
				for (const auto& binding : node->GetTargetBindings())
				{
					VansResolvedAnimationTarget target;
					target.id = binding.id;
					target.diagnostic = "Animation target dependency cycle or unavailable source component";
					input.targets.push_back(std::move(target));
				}
				node->GetController()->SetAnimationExternalInput(std::move(input));
				node->PrepareAnimationFrame(CreateAnimationFrameContext(*node, purpose, deltaTime));
				node->GatherAnimationWorldQueries();
				std::vector<VansWorldQueryResult> results;
				VansAnimationWorldQueryBatch::Execute(node->GetAnimationWorldQueries(), results);
				node->ResolveAnimationWorldQueries(results);
				if (gameplay) ApplyRagdollPose(*node);
			}
        return false;
    }
    return true;
}
}
