#include "VansEntityRegistry.h"

#include <algorithm>

namespace Vans
{
void VansEntityRegistry::PublishSourceChange(VansRuntimeSourceChangeKind kind, VansEntityHandle entity)
{
    if (m_SourceChangeObserver) m_SourceChangeObserver({kind, entity, {}});
}
VansEntityHandle VansEntityRegistry::CreateEntity(const VansEntityCreateDesc& desc)
{
	std::uint32_t index = VansInvalidRuntimeIndex;
	if (!m_FreeSlots.empty())
	{
		index = m_FreeSlots.back();
		m_FreeSlots.pop_back();
	}
	else
	{
		index = static_cast<std::uint32_t>(m_Slots.size());
		m_Slots.push_back(Slot{});
	}

	Slot& slot = m_Slots[index];
	slot.alive = true;
	slot.record = VansEntityRecord{};
	slot.record.stableGuid = desc.stableGuid;
	slot.record.name = desc.name;
	slot.record.selfActive = desc.active;
	slot.record.hierarchyActive = desc.active;
	const VansEntityHandle handle{ index, slot.generation };

	if (!desc.stableGuid.empty())
		m_GuidIndex[desc.stableGuid] = handle;
	++m_AliveCount;
	++m_LookupRevision;

	if (desc.parent.IsValid())
		SetParent(handle, desc.parent);
	PublishSourceChange(VansRuntimeSourceChangeKind::EntityCreated, handle);
	return handle;
}

bool VansEntityRegistry::DestroyEntity(VansEntityHandle entity, VansDestroyChildrenPolicy childrenPolicy,
	std::vector<VansEntityHandle>* activityChanges, std::vector<VansEntityHandle>* destroyedOwners)
{
	auto* root = Edit(entity);
	if (!root)
		return false;

	if (childrenPolicy != VansDestroyChildrenPolicy::DestroyChildren)
	{
		const VansEntityHandle newParent =
			childrenPolicy == VansDestroyChildrenPolicy::ReparentToParent ? root->parent : VansEntityHandle{};
		std::vector<VansEntityHandle> children;
		children.swap(root->children);
		for (VansEntityHandle child : children)
			SetParent(child, newParent, activityChanges);
	}

	// Only the root has a surviving parent. Keep component retirement in preorder
	// and slot recycling in postorder without erasing each child from a dying list.
	RemoveFromParent(entity);
	std::size_t nextChild = 0;
	for (;;)
	{
		auto& slot = m_Slots[entity.index];
		if (nextChild == 0 && destroyedOwners)
			destroyedOwners->push_back(entity);
		if (nextChild < slot.record.children.size())
		{
			m_Branches.push_back({entity, nextChild + 1});
			entity = slot.record.children[nextChild];
			nextChild = 0;
			continue;
		}
		RemoveIndexes(slot.record);
		slot.record = {};
		slot.alive = false;
		slot.generation = NextRuntimeGeneration(slot.generation);
		m_FreeSlots.push_back(entity.index);
		--m_AliveCount;
		++m_LookupRevision;
		PublishSourceChange(VansRuntimeSourceChangeKind::EntityDestroyed, entity);
		if (m_Branches.empty()) break;
		entity = m_Branches.back().parent;
		nextChild = m_Branches.back().nextChild;
		m_Branches.pop_back();
	}
	return true;
}

bool VansEntityRegistry::IsAlive(VansEntityHandle entity) const
{
	return entity.index < m_Slots.size() &&
		m_Slots[entity.index].alive &&
		m_Slots[entity.index].generation == entity.generation;
}

VansEntityHandle VansEntityRegistry::FindByGuid(const std::string& guid) const
{
	const auto it = m_GuidIndex.find(guid);
	return it != m_GuidIndex.end() && IsAlive(it->second) ? it->second : VansEntityHandle{};
}

bool VansEntityRegistry::SetName(VansEntityHandle entity, const std::string& name)
{
	VansEntityRecord* record = Edit(entity);
	if (!record)
		return false;
	record->name = name;
	return true;
}

bool VansEntityRegistry::SetParent(VansEntityHandle child, VansEntityHandle parent,
	std::vector<VansEntityHandle>* activityChanges)
{
	auto* childRecord = Edit(child);
	if (!childRecord || (parent.IsValid() && !IsAlive(parent)) || child == parent)
		return false;

	// A leaf cannot already be an ancestor of another entity.
	if (!childRecord->children.empty())
	{
		for (auto cursor = parent; cursor.IsValid();)
		{
			const auto* ancestor = Get(cursor);
			if (!ancestor || cursor == child) return false;
			cursor = ancestor->parent;
		}
	}

	RemoveFromParent(child);
	childRecord->parent = parent;
	if (parent.IsValid())
		Edit(parent)->children.push_back(child);
	RefreshHierarchyActive(child, activityChanges);
	PublishSourceChange(VansRuntimeSourceChangeKind::EntityHierarchy, child);
	return true;
}

bool VansEntityRegistry::SetSelfActive(VansEntityHandle entity, bool active,
	std::vector<VansEntityHandle>* activityChanges)
{
	VansEntityRecord* record = Edit(entity);
	if (!record)
		return false;
	if (record->selfActive == active) return true;
	record->selfActive = active;
	RefreshHierarchyActive(entity, activityChanges);
	return true;
}

bool VansEntityRegistry::IsHierarchyActive(VansEntityHandle entity) const
{
	const VansEntityRecord* record = Get(entity);
	return record ? record->hierarchyActive : false;
}

const VansEntityRecord* VansEntityRegistry::Get(VansEntityHandle entity) const
{
	if (!IsAlive(entity))
		return nullptr;
	return &m_Slots[entity.index].record;
}

VansEntityRecord* VansEntityRegistry::Edit(VansEntityHandle entity)
{
	if (!IsAlive(entity))
		return nullptr;
	return &m_Slots[entity.index].record;
}

std::vector<VansEntityHandle> VansEntityRegistry::CollectAliveEntities() const
{
	std::vector<VansEntityHandle> entities;
	entities.reserve(m_AliveCount);
	for (std::uint32_t index = 0; index < m_Slots.size(); ++index)
	{
		const Slot& slot = m_Slots[index];
		if (slot.alive)
			entities.push_back(VansEntityHandle{ index, slot.generation });
	}
	return entities;
}

void VansEntityRegistry::Clear()
{
	++m_LookupRevision;
	m_GuidIndex.clear();
	m_FreeSlots.clear();
	m_FreeSlots.reserve(m_Slots.size());
	for (std::size_t index = m_Slots.size(); index > 0; --index)
	{
		Slot& slot = m_Slots[index - 1];
		if (slot.alive)
			slot.generation = NextRuntimeGeneration(slot.generation);
		slot.record = VansEntityRecord{};
		slot.alive = false;
		m_FreeSlots.push_back(static_cast<std::uint32_t>(index - 1));
	}
	m_AliveCount = 0;
	PublishSourceChange(VansRuntimeSourceChangeKind::EntitiesCleared);
}

void VansEntityRegistry::RemoveFromParent(VansEntityHandle entity)
{
	VansEntityRecord* record = Edit(entity);
	if (!record || !record->parent.IsValid())
		return;
	VansEntityRecord* parent = Edit(record->parent);
	if (parent)
	{
		auto& children = parent->children;
		children.erase(std::remove(children.begin(), children.end(), entity), children.end());
	}
	record->parent = VansEntityHandle{};
}

void VansEntityRegistry::RefreshHierarchyActive(VansEntityHandle entity,
	std::vector<VansEntityHandle>* activityChanges)
{
	// Activity propagation never edits the tree. Keep a cursor per branch instead
	// of copying every sibling or using one native stack frame per level.
	for (;;)
	{
		auto& record = m_Slots[entity.index].record;
		const bool active = record.selfActive && (!record.parent.IsValid() || IsHierarchyActive(record.parent));
		if (record.hierarchyActive != active)
		{
			record.hierarchyActive = active;
			if (activityChanges) activityChanges->push_back(entity);
			PublishSourceChange(VansRuntimeSourceChangeKind::EntityActivity, entity);
			const auto& children = record.children;
			if (!children.empty())
			{
				if (children.size() > 1)
					m_Branches.push_back({entity, 1});
				entity = children.front();
				continue;
			}
		}
		if (m_Branches.empty()) return;
		auto& branch = m_Branches.back();
		const auto& children = m_Slots[branch.parent.index].record.children;
		entity = children[branch.nextChild++];
		if (branch.nextChild == children.size()) m_Branches.pop_back();
	}
}

void VansEntityRegistry::RemoveIndexes(const VansEntityRecord& record)
{
	if (!record.stableGuid.empty())
	{
		const auto it = m_GuidIndex.find(record.stableGuid);
		if (it != m_GuidIndex.end())
			m_GuidIndex.erase(it);
	}
}
}
