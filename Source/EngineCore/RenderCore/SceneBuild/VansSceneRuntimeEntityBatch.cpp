#include "VansSceneAssembly.h"
#include "VansSceneVehicleComponentBuilder.h"
#include "../../SceneCore/VansSceneProjectContext.h"
#include "../VansRenderNode.h"
#include "../VulkanCore/VansMesh.h"
#include "../../SceneCore/VansSceneObjectBuildPlan.h"
#include "../../ScriptCore/VansScriptContext.h"
#include <algorithm>
#include <unordered_map>
#include <unordered_set>
#include <stdexcept>
#include "../../RuntimeCore/VansThreadContract.h"

Vans::VansSceneEntityBatchResult VansGraphics::VansSceneAssembly::CreateEntityBatch(
	VansScene& scene,
	VkDevice& device,
	const Vans::VansSceneObjectBuildPlan& buildPlan,
	const Vans::VansSceneProjectContext& project)
{
	return VansSceneAssembly(scene).CreateEntityBatchInternal(
		device, buildPlan, project);
}

Vans::VansSceneEntityBatchResult VansGraphics::VansSceneAssembly::CreateEntityBatchInternal(
    VkDevice& device,
    const Vans::VansSceneObjectBuildPlan& buildPlan,
    const Vans::VansSceneProjectContext& project)
{
    VANS_ASSERT_MAIN_THREAD();
	Vans::VansSceneEntityBatchResult result;
	if (!m_Scene.IsSceneReady())
	{
		result.error = "Runtime entity batch requires a ready Scene";
		return result;
	}
	if (!project.IsCurrent() || m_Scene.m_SceneProjectGeneration != project.generation ||
		m_Scene.m_SceneProjectRepository != &project.repository)
	{
		result.error = "Runtime entity batch belongs to a different project session";
		return result;
	}
	if (!m_RuntimeWorld ||
		!m_GameplayRuntime || !m_GameplayRuntime->IsInitialized() ||
		!m_TimelineRuntime || !m_AIWorld || !m_CameraControlArbiter)
	{
		result.error = "Runtime entity batch requires initialized Scene runtimes";
		return result;
	}
	if (!VansSceneVehicleComponentBuilder::ValidateCapacity(buildPlan, &m_Scene, result.error))
		return result;

    std::unordered_set<std::string> identities;
	std::unordered_map<std::string, const Vans::VansSceneObjectBuildConfig*> batchObjects;
    for (const auto& object : buildPlan.objects)
    {
        if (object.entityGuid.empty() || m_Scene.FindObjectByGuid(object.entityGuid) ||
			!identities.insert(object.entityGuid).second)
		{
			result.error = "Runtime entity identity collision: " + object.entityGuid;
			return result;
		}
        const auto model = object.ResolveModelAssetGuid();
        if (!model.empty() && !m_Scene.GetMeshAsset(model))
		{
			result.error = "Runtime entity model has not been preloaded: " + model;
			return result;
		}
		batchObjects.emplace(object.entityGuid, &object);
    }
	if (identities.empty())
	{
		result.error = "Empty runtime entity batch";
		return result;
	}

	std::unordered_map<std::string, std::string> parentByChild;
	for (const auto& object : buildPlan.objects)
	{
		if (!object.parent)
			continue;
		if (!object.parent->IsValid())
		{
			result.error = "Runtime entity has an invalid parent: " + object.entityGuid;
			return result;
		}
		const std::string parentGuid = object.parent->entityGuid.ToString();
		if (parentGuid == object.entityGuid)
		{
			result.error = "Runtime entity cannot parent itself: " + object.entityGuid;
			return result;
		}
		const auto batchParent = batchObjects.find(parentGuid);
		if (batchParent == batchObjects.end())
		{
			VansScriptObject* parent = m_Scene.FindObjectByGuid(parentGuid);
			if (!parent || parent->m_TransformID == UINT32_MAX)
			{
				result.error = "Runtime entity parent is unavailable: " + parentGuid;
				return result;
			}
		}
		parentByChild.emplace(object.entityGuid, parentGuid);
	}
	for (const auto& [childGuid, ignored] : parentByChild)
	{
		std::unordered_set<std::string> path;
		std::string current = childGuid;
		while (batchObjects.count(current) > 0)
		{
			if (!path.insert(current).second)
			{
				result.error = "Runtime entity parent cycle contains: " + current;
				return result;
			}
			const auto parent = parentByChild.find(current);
			if (parent == parentByChild.end())
				break;
			current = parent->second;
		}
	}

    const auto existingNodes = m_Scene.CollectSSBOManagedRenderNodes();
    const std::unordered_set<VansRenderNode*> existingRenderNodes(existingNodes.begin(), existingNodes.end());
    VansSceneObjectBuildResult objectBuild =
        BuildObjectsInternal(device, buildPlan, project);
    if(objectBuild.m_Built) objectBuild=InitializeDomainsInternal(project);
    if (objectBuild.m_Built)
    {
        // The EngineAPI caller has reached the existing render idle boundary.
        // Initial scene loading prepares these resources globally; incremental
        // authoring batches must initialize only the nodes they just created.
        try
        {
            for (auto* node : m_Scene.CollectSSBOManagedRenderNodes())
            {
                if (!node || existingRenderNodes.count(node)) continue;
                const auto slot = m_Scene.AllocateTransformSlot();
                if (slot == TransformSlotAllocator::INVALID_SLOT)
                    throw std::runtime_error("Runtime entity transform capacity exhausted");
                node->m_TransfromIndex = static_cast<int>(slot);
                node->BeforeDrawCall();
                if (!m_Scene.SetInstanceTransformData(node->GetPreparedModelData(), slot))
                    throw std::runtime_error("Runtime entity transform initialization failed");
                node->CreateDescriptorSets(m_Scene.m_Camera, m_Scene.m_LightManager, m_Scene.m_MaterialManager);
            }
        }
        catch (const std::exception& exception)
        {
            objectBuild.m_Built = false;
            objectBuild.m_Error = exception.what();
        }
    }
    bool success = objectBuild.m_Built;
    for (const auto& object : buildPlan.objects)
        success = (m_Scene.FindObjectByGuid(object.entityGuid) != nullptr) && success;
    if (success)
    {
        const bool addsRayTracingGeometry = std::any_of(m_Scene.m_OpaqueRenderNodes.begin(),
            m_Scene.m_OpaqueRenderNodes.end(), [&](const auto* node)
            {
                return node && identities.count(node->m_EntityGuid.empty() ? node->m_ParentEntityGuid : node->m_EntityGuid) &&
                    node->IsEnabled() &&
                    node->m_RayTracingEnabled && !node->m_HasSkeletonBone && !node->m_AnimationEnabled &&
                    !node->m_ClothRenderBinding && node->m_Mesh && node->m_Mesh->m_SupportRayTracing;
            });
        if (addsRayTracingGeometry)
            success = m_Scene.ReplaceRayTracingGeometry({}, objectBuild.m_Error);
    }
    if (!success)
    {
        for (auto it = buildPlan.objects.rbegin(); it != buildPlan.objects.rend(); ++it)
            if (auto* object = m_Scene.FindObjectByGuid(it->entityGuid))
				m_Scene.DestroyEntity(object);
		result.error = objectBuild.m_Error.empty()
			? "Runtime entity batch could not initialize its components"
			: objectBuild.m_Error;
		return result;
    }
	result.success = true;
	for (const auto& object : buildPlan.objects)
		result.entityGuids.push_back(object.entityGuid);
	return result;
}
