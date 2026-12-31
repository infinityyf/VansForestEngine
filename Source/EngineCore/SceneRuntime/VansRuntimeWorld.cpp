#include "VansRuntimeWorld.h"

#include "../RuntimeCore/VansFramePhase.h"
#include "../RuntimeCore/VansThreadContract.h"

#include <cassert>
#include <tuple>

namespace Vans
{
bool VansRuntimeComponentTypeMatches(
	std::uint16_t typeId,
	const std::type_info& valueType)
{
	switch (typeId)
	{
	case VansRuntimeComponentType_Render: return valueType == typeid(VansRuntimeRenderComponent);
	case VansRuntimeComponentType_Physics: return valueType == typeid(VansRuntimePhysicsComponent);
	case VansRuntimeComponentType_Cloth: return valueType == typeid(VansRuntimeClothComponent);
    case VansRuntimeComponentType_HairPhysics: return valueType == typeid(VansRuntimeHairPhysicsComponent);
	case VansRuntimeComponentType_CharacterController:
		return valueType == typeid(VansRuntimeCharacterControllerComponent);
	case VansRuntimeComponentType_DirectionalLight:
	case VansRuntimeComponentType_PointLight:
	case VansRuntimeComponentType_SpotLight:
	case VansRuntimeComponentType_RectLight:
		return valueType == typeid(VansRuntimeLightComponent);
	case VansRuntimeComponentType_Camera: return valueType == typeid(VansRuntimeCameraComponent);
    case VansRuntimeComponentType_PostProcessVolume:return valueType==typeid(VansRuntimePostProcessVolumeComponent);
	case VansRuntimeComponentType_Audio: return valueType == typeid(VansRuntimeAudioComponent);
	case VansRuntimeComponentType_AudioReverbZone:
	case VansRuntimeComponentType_AudioVolume:
		return valueType == typeid(VansRuntimeAudioReverbZoneComponent);
	case VansRuntimeComponentType_Video: return valueType == typeid(VansRuntimeVideoComponent);
	case VansRuntimeComponentType_Particle: return valueType == typeid(VansRuntimeParticleComponent);
	case VansRuntimeComponentType_Animation: return valueType == typeid(VansRuntimeAnimationComponent);
	case VansRuntimeComponentType_Ragdoll: return valueType == typeid(VansRuntimeRagdollComponent);
	case VansRuntimeComponentType_Vehicle: return valueType == typeid(VansRuntimeVehicleComponent);
	case VansRuntimeComponentType_UI: return valueType == typeid(VansRuntimeUIComponent);
	case VansRuntimeComponentType_Script: return valueType == typeid(VansRuntimeScriptComponent);
	case VansRuntimeComponentType_Transform: return valueType == typeid(VansRuntimeTransformComponent);
	case VansRuntimeComponentType_Timeline: return valueType == typeid(VansRuntimeTimelineComponent);
	case VansRuntimeComponentType_ActionHost: return valueType == typeid(VansRuntimeActionHostComponent);
	case VansRuntimeComponentType_NavigationSurface:
		return valueType == typeid(VansRuntimeNavigationSurfaceComponent);
	case VansRuntimeComponentType_NavigationSource:
		return valueType == typeid(VansRuntimeNavigationSourceComponent);
	case VansRuntimeComponentType_NavigationModifier:
		return valueType == typeid(VansRuntimeNavigationModifierComponent);
    case VansRuntimeComponentType_NavigationObstacle:
        return valueType == typeid(VansRuntimeNavigationObstacleComponent);
    case VansRuntimeComponentType_NavigationLink:
        return valueType == typeid(VansRuntimeNavigationLinkComponent);
	case VansRuntimeComponentType_NavigationAgent:
		return valueType == typeid(VansRuntimeNavigationAgentComponent);
	case VansRuntimeComponentType_AIAgent: return valueType == typeid(VansRuntimeAIAgentComponent);
	default: return true;
	}
}

void VansRuntimeWorld::SetSourceChangeObserver(VansRuntimeSourceChangeObserver observer)
{
    m_SourceChangeObserver = std::move(observer);
    m_Entities.SetSourceChangeObserver(m_SourceChangeObserver);
    for (auto& entry : m_ComponentStorages) entry.second->SetSourceChangeObserver(m_SourceChangeObserver);
}

VansEntityHandle VansRuntimeWorld::CreateEntity(const VansEntityCreateDesc& desc)
{
	return m_Entities.CreateEntity(desc);
}

bool VansRuntimeWorld::DestroyEntity(VansEntityHandle entity, VansDestroyChildrenPolicy childrenPolicy)
{
	std::vector<VansEntityHandle> destroyedEntities;
	const bool destroyed = m_Entities.DestroyEntity(entity, childrenPolicy, &m_ActivityChanges, &destroyedEntities);
	if (destroyed)
	{
		for (VansEntityHandle destroyedEntity : destroyedEntities)
			RemoveComponentsOwnedBy(destroyedEntity);
		OnHierarchyMutation();
	}
	return destroyed;
}

bool VansRuntimeWorld::SetEntityName(VansEntityHandle entity, const std::string& name)
{
	return m_Entities.SetName(entity, name);
}

bool VansRuntimeWorld::SetEntityActive(VansEntityHandle entity, bool active)
{
	const bool changed = m_Entities.SetSelfActive(entity, active, &m_ActivityChanges);
	if (changed)
		OnHierarchyMutation();
	return changed;
}

bool VansRuntimeWorld::SetComponentEnabled(VansComponentHandle component, bool enabled)
{
	IVansComponentStorage* storage = FindStorage(component.typeId);
	const auto* header = storage ? storage->GetHeaderUntyped(component) : nullptr;
	return header && storage->SetEnabled(component, enabled, m_Entities.IsHierarchyActive(header->owner),
		m_Commit ? &m_Commit->enabledChanges : nullptr);
}

bool VansRuntimeWorld::RemoveComponent(VansComponentHandle component)
{
	IVansComponentStorage* storage = FindStorage(component.typeId);
	return storage ? storage->Remove(component) : false;
}

VansComponentHandle VansRuntimeWorld::FindComponentByGuid(
	const std::string& componentGuid,
	std::uint16_t typeId) const
{
	if (componentGuid.empty())
		return VansComponentHandle{};
	if (typeId != VansInvalidComponentTypeId)
	{
		const IVansComponentStorage* storage = FindStorage(typeId);
		return storage ? storage->FindByStableGuid(componentGuid) : VansComponentHandle{};
	}
	for (const auto& entry : m_ComponentStorages)
	{
		VansComponentHandle handle = entry.second->FindByStableGuid(componentGuid);
		if (handle.IsValid())
			return handle;
	}
	return VansComponentHandle{};
}

const VansComponentHeader* VansRuntimeWorld::GetComponentHeader(VansComponentHandle component) const
{
	const IVansComponentStorage* storage = FindStorage(component.typeId);
	return storage ? storage->GetHeaderUntyped(component) : nullptr;
}

bool VansRuntimeWorld::IsComponentSelfEnabled(VansComponentHandle component) const
{
	const VansComponentHeader* header = GetComponentHeader(component);
	return header ? header->selfEnabled : false;
}

bool VansRuntimeWorld::IsComponentEffectivelyEnabled(VansComponentHandle component) const
{
	const VansComponentHeader* header = GetComponentHeader(component);
	return header ? header->effectiveEnabled : false;
}

VansComponentHandle VansRuntimeWorld::FindComponentOwnedBy(VansEntityHandle entity, std::uint16_t typeId) const
{
	const IVansComponentStorage* storage = m_Entities.IsAlive(entity) ? FindStorage(typeId) : nullptr;
	return storage ? storage->FindFirstOwnedBy(entity) : VansComponentHandle{};
}

std::vector<VansComponentHandle> VansRuntimeWorld::CollectComponentsOwnedBy(VansEntityHandle entity) const
{
	std::vector<VansComponentHandle> components;
	if (!m_Entities.IsAlive(entity))
		return components;
	for (const auto& entry : m_ComponentStorages)
		entry.second->CollectOwnedBy(entity, components);
	return components;
}

std::vector<VansComponentHandle> VansRuntimeWorld::CollectComponentsInSubtree(VansEntityHandle entity) const
{
	std::vector<VansComponentHandle> components;
	if (!m_Entities.IsAlive(entity))
		return components;

	std::vector<VansEntityHandle> stack;
	stack.push_back(entity);
	while (!stack.empty())
	{
		const VansEntityHandle current = stack.back();
		stack.pop_back();
		for (const auto& entry : m_ComponentStorages)
			entry.second->CollectOwnedBy(current, components);

		const VansEntityRecord* record = m_Entities.Get(current);
		if (!record)
			continue;
		for (VansEntityHandle child : record->children)
			stack.push_back(child);
	}
	return components;
}

bool VansRuntimeWorld::SetParent(VansEntityHandle entity, VansEntityHandle parent)
{
	const bool changed = m_Entities.SetParent(entity, parent, &m_ActivityChanges);
	if (changed)
		OnHierarchyMutation();
	return changed;
}

IVansComponentStorage* VansRuntimeWorld::FindStorage(std::uint16_t typeId)
{
	const auto it = m_ComponentStorages.find(typeId);
	return it != m_ComponentStorages.end() ? it->second.get() : nullptr;
}

const IVansComponentStorage* VansRuntimeWorld::FindStorage(std::uint16_t typeId) const
{
	const auto it = m_ComponentStorages.find(typeId);
	return it != m_ComponentStorages.end() ? it->second.get() : nullptr;
}

VansRuntimeCommandCommitResult VansRuntimeWorld::CommitCommands(
	VansRuntimeCommandCommitPoint commitPoint)
{
	VANS_ASSERT_MAIN_THREAD();
	VANS_ASSERT_FRAME_PHASE(VansFramePhase::GameLogic);
	assert(!m_Commit);
	if (m_Commit)
		return {};

	(void)commitPoint;
	std::vector<VansEntityCommand> commands = m_Commands.TakeCommands();
	VansRuntimeCommandCommitResult result;
	result.consumedCommandCount = commands.size();
	m_Commit = &result;
	for (VansEntityCommand& command : commands)
		command(*this);
	auto& changes = result.enabledChanges;
	// 层级刷新按组件去重。只有直接写入才可能重复或与刷新重叠。
	const bool directWrites = !changes.empty();
	FlushActivityChanges();
	m_Commit = nullptr;
	if (directWrites && changes.size() > 1)
	{
		std::sort(changes.begin(), changes.end(), [](const auto& a, const auto& b) {
			return std::tie(a.typeId, a.index, a.generation) < std::tie(b.typeId, b.index, b.generation);
		});
		changes.erase(std::unique(changes.begin(), changes.end()), changes.end());
	}
	if (result.consumedCommandCount != 0 && m_PostCommitObserver)
		m_PostCommitObserver(*this);
	return result;
}

void VansRuntimeWorld::FlushActivityChanges()
{
	if (m_ActivityChanges.empty())
		return;
	for (auto& entry : m_ComponentStorages)
		entry.second->RefreshOwnerActivity(m_Entities, m_ActivityChanges,
			m_Commit ? &m_Commit->enabledChanges : nullptr);
	m_ActivityChanges.clear();
}

void VansRuntimeWorld::OnHierarchyMutation()
{
	if (!m_Commit)
		FlushActivityChanges();
}

void VansRuntimeWorld::Clear()
{
	m_Commands.Clear();
	m_PostCommitObserver = {};
	m_Commit = nullptr;
	m_ActivityChanges.clear();
	for (auto& entry : m_ComponentStorages)
		entry.second->Clear();
	m_Entities.Clear();
}

void VansRuntimeWorld::RemoveComponentsOwnedBy(VansEntityHandle entity)
{
	for (auto& entry : m_ComponentStorages)
		entry.second->RemoveOwnedBy(entity);
}
}
