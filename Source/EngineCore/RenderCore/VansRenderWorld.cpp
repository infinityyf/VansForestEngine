#include "VansRenderWorld.h"
#include "../Util/VansProfiler.h"

#include <algorithm>
#include <cassert>
#include <iterator>

namespace
{
	std::uint32_t NextGeneration(std::uint32_t generation)
	{
		assert(generation != (std::numeric_limits<std::uint32_t>::max)());
		++generation;
		if (generation == 0)
			generation = 1;
		return generation;
	}
}

void VansGraphics::VansRenderMutationBatch::AddCreate(
	VansRenderProxyHandle handle,
	VansRenderProxyStaticData staticData)
{
	m_Commands.emplace_back(VansCreateRenderProxy{ handle, std::move(staticData) });
}

void VansGraphics::VansRenderMutationBatch::AddUpdate(
	VansRenderProxyHandle handle,
	VansRenderProxyStaticData staticData)
{
	m_Commands.emplace_back(VansUpdateRenderProxy{ handle, std::move(staticData) });
}

void VansGraphics::VansRenderMutationBatch::AddDestroy(VansRenderProxyHandle handle)
{
	m_Commands.emplace_back(VansDestroyRenderProxy{ handle });
}

void VansGraphics::VansRenderMutationBatch::Append(VansRenderMutationBatch&& other)
{
	if (other.m_Commands.empty())
		return;
	m_Commands.reserve(m_Commands.size() + other.m_Commands.size());
	std::move(
		other.m_Commands.begin(),
		other.m_Commands.end(),
		std::back_inserter(m_Commands));
	other.m_Commands.clear();
}

VansGraphics::VansRenderProxyHandle
VansGraphics::VansRenderProxyHandleAllocator::Allocate()
{
	std::uint32_t index = 0;
	if (m_FreeIndices.empty())
	{
		assert(m_Generations.size() < (std::numeric_limits<std::uint32_t>::max)());
		index = static_cast<std::uint32_t>(m_Generations.size());
		m_Generations.push_back(1);
		m_Allocated.push_back(true);
	}
	else
	{
		index = m_FreeIndices.back();
		m_FreeIndices.pop_back();
		assert(index < m_Allocated.size() && !m_Allocated[index]);
		m_Allocated[index] = true;
	}
	++m_ActiveCount;
	return { index, m_Generations[index] };
}

bool VansGraphics::VansRenderProxyHandleAllocator::Release(VansRenderProxyHandle handle)
{
	if (!handle.IsValid() || handle.index >= m_Generations.size() ||
		!m_Allocated[handle.index] || m_Generations[handle.index] != handle.generation)
	{
		return false;
	}

	m_Allocated[handle.index] = false;
	m_Generations[handle.index] = NextGeneration(m_Generations[handle.index]);
	m_FreeIndices.push_back(handle.index);
	--m_ActiveCount;
	return true;
}

bool VansGraphics::VansRenderWorld::Apply(const VansRenderMutationBatch& batch)
{
	if (batch.Empty())
		return true;

	VANS_PROFILE_SCOPE("RenderWorld::ApplyProxyChanges", Vans::ProfileCategory::RenderPrepare);
	// 同槽命令按原序验证。只暂存触及的槽，验证通过后再更新代理与索引。
	m_Changes.clear();
	m_MutationOrder.clear();
	m_MutationOrder.reserve(batch.Size());
	for (std::uint32_t commandIndex = 0; commandIndex < batch.Size(); ++commandIndex)
	{
		const auto handle = std::visit([](const auto& command) { return command.handle; },
			batch.Commands()[commandIndex]);
		m_MutationOrder.push_back((std::uint64_t(handle.index) << 32u) | commandIndex);
	}
	std::sort(m_MutationOrder.begin(), m_MutationOrder.end());

	std::size_t stagedActiveCount = m_ActiveProxyCount;
	for (const auto ordered : m_MutationOrder)
	{
		const auto index = static_cast<std::uint32_t>(ordered >> 32u);
		const auto& command = batch.Commands()[static_cast<std::uint32_t>(ordered)];
		if (m_Changes.empty() || m_Changes.back().index != index)
			m_Changes.push_back({index, index < m_Slots.size() ? m_Slots[index] : Slot{}});
		auto& slot = m_Changes.back().slot;

		if (const auto* create = std::get_if<VansCreateRenderProxy>(&command))
		{
			if (!create->handle.IsValid())
				goto reject;
			if (slot.active || (slot.generation != 0 && slot.generation != create->handle.generation))
				goto reject;
			slot.generation = create->handle.generation;
			slot.active = true;
			slot.staticData = create->staticData;
			++stagedActiveCount;
			continue;
		}
		if (const auto* update = std::get_if<VansUpdateRenderProxy>(&command))
		{
			if (!update->handle.IsValid() || !slot.active || slot.generation != update->handle.generation)
				goto reject;
			slot.staticData = update->staticData;
			continue;
		}

		const auto& destroy = std::get<VansDestroyRenderProxy>(command);
		if (!destroy.handle.IsValid() || !slot.active || slot.generation != destroy.handle.generation)
			goto reject;
		slot.active = false;
		slot.staticData = {};
		slot.generation = NextGeneration(slot.generation);
		--stagedActiveCount;
	}

	{
		const auto size = (std::max)(m_Slots.size(), std::size_t(m_Changes.back().index) + 1);
		if (size > m_Slots.capacity())
			m_Slots.reserve((std::max)(size, m_Slots.capacity() + m_Slots.capacity() / 2));
		// 每个发生变更的代理只验证最终提交的包围盒，一并发布给空间索引与剔除。
		for (auto& change : m_Changes)
		{
			++change.slot.boundsRevision;
			change.slot.hasValidBounds = change.slot.staticData.spatial.bounds.IsValid();
		}
		ApplySpatialChanges();
		m_Slots.resize(size);
		for (auto& change : m_Changes)
			m_Slots[change.index] = std::move(change.slot);
	}
	m_ActiveProxyCount = stagedActiveCount;
	return true;

reject:
	++m_RejectedMutationBatchCount;
	return false;
}

void VansGraphics::VansRenderWorld::ApplySpatialChanges()
{
	VANS_PROFILE_SCOPE("RenderWorld::UpdateStaticBounds", Vans::ProfileCategory::RenderPrepare);
	const auto getViews = [](const Slot& slot) {
		return slot.active && slot.staticData.enabled ? slot.staticData.spatial.views : 0u;
	};
	const auto boundedViews = [](const Slot& slot, std::uint32_t views) {
		return slot.hasValidBounds ? views & slot.staticData.spatial.boundedViews : 0u;
	};
	if (m_StaticBounds.Empty())
	{
		std::vector<VansRenderBoundsIndex::Entry> entries;
		for (auto& [index, slot] : m_Changes)
		{
			const auto views = getViews(slot);
			const auto& spatial = slot.staticData.spatial;
			const auto bounded = boundedViews(slot, views);
			if (bounded)
			{
				slot.boundedEntry = static_cast<std::uint32_t>(entries.size());
				entries.push_back({index, spatial.bounds, true, bounded});
			}
			if (const auto unbounded = views & ~bounded)
			{
				slot.unboundedEntry = static_cast<std::uint32_t>(entries.size());
				entries.push_back({index, {}, false, unbounded});
			}
		}
		if (!entries.empty())
		{
			VansRenderBoundsIndex built;
			built.Build(std::move(entries));
			m_StaticBounds = std::move(built);
		}
		return;
	}

	const auto changed = [&](const SlotChange& change) {
		const auto views = getViews(change.slot);
		if (change.index >= m_Slots.size())
			return views != 0;
		const auto& old = m_Slots[change.index];
		return getViews(old) != views ||
			(views != 0 && !(old.staticData.spatial == change.slot.staticData.spatial));
	};
	const auto count = std::count_if(m_Changes.begin(), m_Changes.end(), changed);
	if (count == 0)
		return;
	m_StaticBounds.ReserveAdditional(std::size_t(count) * 2);
	const auto update = [&](auto& handle, const VansRenderBoundsIndex::Entry& entry) {
		const bool exists = handle != VansRenderBoundsIndex::InvalidIndex;
		if (entry.categoryMask != 0)
		{
			if (exists)
				m_StaticBounds.Replace(handle, entry);
			else
				handle = m_StaticBounds.Insert(entry);
		}
		else if (exists)
		{
			m_StaticBounds.Erase(handle);
			handle = VansRenderBoundsIndex::InvalidIndex;
		}
	};
	for (auto& change : m_Changes)
	{
		if (!changed(change))
			continue;
		auto& [index, slot] = change;
		const auto views = getViews(slot);
		const auto& spatial = slot.staticData.spatial;
		const auto bounded = boundedViews(slot, views);
		update(slot.boundedEntry, {index, spatial.bounds, true, bounded});
		update(slot.unboundedEntry, {index, {}, false, views & ~bounded});
	}
}

void VansGraphics::VansRenderWorld::QueryStaticBounds(
	const VansRenderClipFrustum& frustum, VansRenderSpatialView view,
	std::vector<VansRenderProxyHandle>& visible)
{
	VANS_PROFILE_SCOPE("RenderWorld::QueryStaticBounds", Vans::ProfileCategory::RenderPrepare);
	m_StaticBounds.QueryClipFrustum(frustum, view, m_SpatialQueryIndices, false);
	visible.clear();
	visible.reserve(m_SpatialQueryIndices.size());
	for (const auto index : m_SpatialQueryIndices)
		visible.push_back({index, m_Slots[index].generation});
}

const VansGraphics::VansRenderWorld::Slot*
VansGraphics::VansRenderWorld::ResolveSlot(VansRenderProxyHandle handle) const
{
	if (!handle.IsValid() || handle.index >= m_Slots.size())
		return nullptr;
	const Slot& slot = m_Slots[handle.index];
	return slot.active && slot.generation == handle.generation ? &slot : nullptr;
}

const VansGraphics::VansRenderProxyStaticData*
VansGraphics::VansRenderWorld::Resolve(VansRenderProxyHandle handle) const
{
	const auto* slot = ResolveSlot(handle);
	return slot ? &slot->staticData : nullptr;
}

VansGraphics::VansRenderMainCameraCullDataView
VansGraphics::VansRenderWorld::ResolveMainCameraCullData(VansRenderProxyHandle handle) const
{
	const auto* slot = ResolveSlot(handle);
	if (!slot)
		return {};
	return {slot->staticData.spatialDebugName,
		slot->hasValidBounds ? &slot->staticData.spatial.bounds : nullptr, slot->boundsRevision};
}
