#pragma once

#include "VansRuntimeHandle.h"
#include "VansRuntimeSourceChange.h"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Vans
{
enum class VansDestroyChildrenPolicy
{
	DestroyChildren,
	ReparentToRoot,
	ReparentToParent
};

struct VansEntityCreateDesc
{
	std::string stableGuid;
	std::string name;
	VansEntityHandle parent;
	bool active = true;
};

struct VansEntityRecord
{
	std::string stableGuid;
	std::string name;
	VansEntityHandle parent;
	std::vector<VansEntityHandle> children;
	bool selfActive = true;
	bool hierarchyActive = true;
};

class VansEntityRegistry
{
public:
	VansEntityHandle CreateEntity(const VansEntityCreateDesc& desc);
	bool DestroyEntity(
		VansEntityHandle entity,
		VansDestroyChildrenPolicy childrenPolicy = VansDestroyChildrenPolicy::DestroyChildren,
		std::vector<VansEntityHandle>* activityChanges = nullptr,
		std::vector<VansEntityHandle>* destroyedOwners = nullptr);
	bool IsAlive(VansEntityHandle entity) const;

	VansEntityHandle FindByGuid(const std::string& guid) const;
	// GUID 映射或实体存活集合变化时失效；不代表层级或组件状态的版本。
	std::uint64_t GetLookupRevision() const { return m_LookupRevision; }

	bool SetName(VansEntityHandle entity, const std::string& name);
	// Standalone registries have no component pools. A world collects only owners
	// whose effective activity changed, including descendants and surviving children.
	bool SetParent(VansEntityHandle child, VansEntityHandle parent,
		std::vector<VansEntityHandle>* activityChanges = nullptr);
	bool SetSelfActive(VansEntityHandle entity, bool active,
		std::vector<VansEntityHandle>* activityChanges = nullptr);
	bool IsHierarchyActive(VansEntityHandle entity) const;

	const VansEntityRecord* Get(VansEntityHandle entity) const;
	void SetSourceChangeObserver(VansRuntimeSourceChangeObserver observer) { m_SourceChangeObserver = std::move(observer); }
	std::size_t AliveCount() const { return m_AliveCount; }
	std::vector<VansEntityHandle> CollectAliveEntities() const;
	void Clear();

private:
	VansEntityRecord* Edit(VansEntityHandle entity);
	void PublishSourceChange(VansRuntimeSourceChangeKind kind, VansEntityHandle entity = {});
	VansRuntimeSourceChangeObserver m_SourceChangeObserver;
	struct Slot
	{
		VansEntityRecord record;
		std::uint32_t generation = 1;
		bool alive = false;
	};

	void RemoveFromParent(VansEntityHandle entity);
	void RefreshHierarchyActive(VansEntityHandle entity, std::vector<VansEntityHandle>* activityChanges);
	void RemoveIndexes(const VansEntityRecord& record);

	// Source observers cannot re-enter the registry. Both walks empty this stack.
	struct Branch { VansEntityHandle parent; std::size_t nextChild; };
	std::vector<Branch> m_Branches;
	std::vector<Slot> m_Slots;
	std::vector<std::uint32_t> m_FreeSlots;
	std::unordered_map<std::string, VansEntityHandle> m_GuidIndex;
	std::size_t m_AliveCount = 0;
	std::uint64_t m_LookupRevision = 1;
};
}
