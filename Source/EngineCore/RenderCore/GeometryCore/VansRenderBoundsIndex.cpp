#include "VansRenderBoundsIndex.h"
#include "../../Util/VansProfiler.h"

#include <algorithm>
#include <limits>
#include <utility>

using namespace VansGraphics;

namespace
{
bool Overlaps(const VansRenderAABB& a, const VansRenderAABB& b)
{
	return glm::all(glm::lessThanEqual(a.min, b.max)) &&
		glm::all(glm::greaterThanEqual(a.max, b.min));
}

VansRenderAABB Merge(const VansRenderAABB& a, const VansRenderAABB& b)
{
	return {glm::min(a.min, b.min), glm::max(a.max, b.max)};
}

VansRenderAABB FrustumEnvelope(const VansRenderBounds& bounds)
{
	// 裁剪父节点必须同时包住实际 AABB 和叶测试使用的 OBB。
	const auto& obb = bounds.obb;
	const glm::vec3 extent = glm::abs(obb.axisX) * obb.halfExtent.x +
		glm::abs(obb.axisY) * obb.halfExtent.y + glm::abs(obb.axisZ) * obb.halfExtent.z;
	return Merge(bounds.aabb, {obb.center - extent, obb.center + extent});
}

double Area(const VansRenderAABB& bounds)
{
	const glm::dvec3 size = glm::dvec3(bounds.max) - glm::dvec3(bounds.min);
	return size.x * size.y + size.y * size.z + size.z * size.x;
}

bool IsBounded(const VansRenderBoundsIndex::Entry& entry)
{
	return entry.hasBounds && entry.bounds.IsValid();
}

template<typename T>
void ReserveGrowth(std::vector<T>& values, std::size_t additional)
{
	const auto required = values.size() + additional;
	if (required > values.capacity())
		values.reserve((std::max)(required, values.capacity() + values.capacity() / 2));
}
}

bool VansRenderBoundsIndex::IntersectsAABB(const VansRenderAABB& bounds) const
{
	return m_Root != InvalidIndex && bounds.IsValid() && IntersectsAABB(m_Root, bounds);
}

std::vector<VansRenderAABB> VansRenderBoundsIndex::CaptureBoundedAABBs() const
{
    std::vector<VansRenderAABB> result;
    for (const auto& entry : m_Entries)
        if (IsBounded(entry)) result.push_back(entry.bounds.aabb);
    return result;
}

VansRenderAABB VansRenderBoundsIndex::BoundedExtent() const
{
	// 固定世界布局使用原始 AABB 范围，避免裁剪用的 OBB 余量影响网格对齐。
	VansRenderAABB extent;
	for (const auto& entry : m_Entries)
		if (IsBounded(entry))
			extent = Merge(extent, entry.bounds.aabb);
	return extent;
}

bool VansRenderBoundsIndex::IntersectsAABB(std::uint32_t nodeIndex, const VansRenderAABB& bounds) const
{
	const Node& node = m_Nodes[nodeIndex];
	if (!Overlaps(node.bounds, bounds)) return false;
	if (!node.IsLeaf())
		return IntersectsAABB(node.left, bounds) || IntersectsAABB(node.right, bounds);
	for (std::uint32_t i = 0; i < node.count; ++i)
		if (Overlaps(m_Entries[node.entries[i]].bounds.aabb, bounds)) return true;
	return false;
}

void VansRenderBoundsIndex::Update(const std::vector<Entry>& entries)
{
	const auto rebuild = [&] {
		VANS_PROFILE_SCOPE("BoundsIndex::Rebuild", Vans::ProfileCategory::RenderPrepare);
		Build(entries);
	};
	if (entries.size() != m_Entries.size() || !m_FreeEntries.empty())
	{
		rebuild();
		return;
	}
	bool changed = false;
	for (std::size_t i = 0; i < entries.size(); ++i)
	{
		const Entry& a = entries[i];
		const Entry& b = m_Entries[i];
		const bool boundsChanged = a.hasBounds != b.hasBounds || !SameRenderQueryBounds(a.bounds, b.bounds);
		// Equal query inputs have equal boundedness. Combine the two former scans;
		// a later topology change rebuilds from the complete input, including any
		// prefix updated here, before a query can observe the index.
		if (a.sourceIndex != b.sourceIndex || (boundsChanged && IsBounded(a) != IsBounded(b)))
		{
			rebuild();
			return;
		}
		if (boundsChanged || a.categoryMask != b.categoryMask)
		{
			m_Entries[i] = a;
			changed = true;
		}
	}
	if (changed)
	{
		VANS_PROFILE_SCOPE("BoundsIndex::Refit", Vans::ProfileCategory::RenderPrepare);
		if (m_Root != InvalidIndex)
			RefitSubtree(m_Root);
	}
}

void VansRenderBoundsIndex::ReserveAdditional(std::size_t count)
{
	ReserveGrowth(m_Entries, count > m_FreeEntries.size() ? count - m_FreeEntries.size() : 0);
	ReserveGrowth(m_EntryLocations, count > m_FreeEntries.size() ? count - m_FreeEntries.size() : 0);
	ReserveGrowth(m_Unbounded, count);
	ReserveGrowth(m_FreeEntries, count);
	ReserveGrowth(m_Nodes, count * 2 > m_FreeNodes.size() ? count * 2 - m_FreeNodes.size() : 0);
	ReserveGrowth(m_FreeNodes, count * 2);
}

VansRenderBoundsIndex::EntryIndex VansRenderBoundsIndex::Insert(const Entry& entry)
{
	EntryIndex index;
	if (m_FreeEntries.empty())
	{
		index = static_cast<EntryIndex>(m_Entries.size());
		m_Entries.push_back(entry);
		m_EntryLocations.push_back(InvalidIndex);
	}
	else
	{
		index = m_FreeEntries.back();
		m_FreeEntries.pop_back();
		m_Entries[index] = entry;
	}
	Attach(index);
	return index;
}

void VansRenderBoundsIndex::Replace(EntryIndex index, const Entry& entry)
{
	auto& previous = m_Entries[index];
	const bool wasBounded = IsBounded(previous);
	const bool bounded = IsBounded(entry);
	if (wasBounded != bounded ||
		(bounded && !Overlaps(m_Nodes[m_EntryLocations[index]].bounds, FrustumEnvelope(entry.bounds))))
	{
		Detach(index);
		previous = entry;
		Attach(index);
		return;
	}
	const bool changed = previous.categoryMask != entry.categoryMask ||
		!SameRenderQueryBounds(previous.bounds, entry.bounds);
	previous = entry;
	if (bounded && changed)
		RefitBranch(m_EntryLocations[index]);
}

void VansRenderBoundsIndex::Erase(EntryIndex index)
{
	Detach(index);
	m_Entries[index].hasBounds = false;
	m_FreeEntries.push_back(index);
}

void VansRenderBoundsIndex::RefitNode(std::uint32_t nodeIndex)
{
	auto& node = m_Nodes[nodeIndex];
	if (node.IsLeaf())
	{
		node.bounds = {};
		node.categoryMask = 0;
		for (std::uint32_t i = 0; i < node.count; ++i)
		{
			const auto& entry = m_Entries[node.entries[i]];
			node.bounds = Merge(node.bounds, FrustumEnvelope(entry.bounds));
			node.categoryMask |= entry.categoryMask;
		}
		return;
	}
	const auto& left = m_Nodes[node.left];
	const auto& right = m_Nodes[node.right];
	node.bounds = Merge(left.bounds, right.bounds);
	node.categoryMask = left.categoryMask | right.categoryMask;
	node.count = left.count + right.count;
}

void VansRenderBoundsIndex::RefitBranch(std::uint32_t nodeIndex)
{
	for (; nodeIndex != InvalidIndex; nodeIndex = m_Nodes[nodeIndex].parent)
		RefitNode(nodeIndex);
}

void VansRenderBoundsIndex::RefitSubtree(std::uint32_t nodeIndex)
{
	const auto& node = m_Nodes[nodeIndex];
	if (!node.IsLeaf())
	{
		RefitSubtree(node.left);
		RefitSubtree(node.right);
	}
	RefitNode(nodeIndex);
}

void VansRenderBoundsIndex::Build(std::vector<Entry> entries)
{
	m_Entries = std::move(entries);
	m_EntryLocations.resize(m_Entries.size());
	m_Unbounded.clear();
	m_FreeEntries.clear();
	m_Nodes.clear();
	m_FreeNodes.clear();
	m_Root = InvalidIndex;
	std::vector<EntryIndex> bounded;
	bounded.reserve(m_Entries.size());
	for (std::uint32_t i = 0; i < m_Entries.size(); ++i)
	{
		if (IsBounded(m_Entries[i]))
			bounded.push_back(i);
		else
		{
			m_EntryLocations[i] = static_cast<std::uint32_t>(m_Unbounded.size());
			m_Unbounded.push_back(i);
		}
	}
	if (!bounded.empty())
	{
		m_Root = AllocateNode();
		BuildNode(m_Root, bounded.data(), bounded.data() + bounded.size(), InvalidIndex);
	}
}

std::uint32_t VansRenderBoundsIndex::AllocateNode()
{
	if (!m_FreeNodes.empty())
	{
		const auto index = m_FreeNodes.back();
		m_FreeNodes.pop_back();
		return index;
	}
	const auto index = static_cast<std::uint32_t>(m_Nodes.size());
	m_Nodes.emplace_back();
	return index;
}

void VansRenderBoundsIndex::BuildNode(
	std::uint32_t nodeIndex, EntryIndex* first, EntryIndex* last, std::uint32_t parent)
{
	const auto count = static_cast<std::size_t>(last - first);
	m_Nodes[nodeIndex] = {};
	m_Nodes[nodeIndex].parent = parent;
	if (count <= LeafCapacity)
	{
		auto& node = m_Nodes[nodeIndex];
		node.count = static_cast<std::uint32_t>(count);
		std::copy(first, last, node.entries.begin());
		for (auto it = first; it != last; ++it)
			m_EntryLocations[*it] = nodeIndex;
		RefitNode(nodeIndex);
		return;
	}

	glm::vec3 centroidMin((std::numeric_limits<float>::max)());
	glm::vec3 centroidMax(-(std::numeric_limits<float>::max)());
	for (auto it = first; it != last; ++it)
	{
		const auto& bounds = m_Entries[*it].bounds.aabb;
		const glm::vec3 center = (bounds.min + bounds.max) * 0.5f;
		centroidMin = glm::min(centroidMin, center);
		centroidMax = glm::max(centroidMax, center);
	}
	const glm::vec3 extent = centroidMax - centroidMin;
	int axis = 0;
	if (extent.y > extent.x) axis = 1;
	if (extent.z > extent[axis]) axis = 2;
	auto* middle = first + count / 2;
	std::nth_element(first, middle, last,
		[&](EntryIndex a, EntryIndex b)
		{
			const auto& left = m_Entries[a].bounds.aabb;
			const auto& right = m_Entries[b].bounds.aabb;
			return double(left.min[axis]) + left.max[axis] < double(right.min[axis]) + right.max[axis];
		});
	const auto left = AllocateNode();
	const auto right = AllocateNode();
	BuildNode(left, first, middle, nodeIndex);
	BuildNode(right, middle, last, nodeIndex);
	m_Nodes[nodeIndex].left = left;
	m_Nodes[nodeIndex].right = right;
	RefitNode(nodeIndex);
}

void VansRenderBoundsIndex::Attach(EntryIndex index)
{
	const auto& entry = m_Entries[index];
	if (!IsBounded(entry))
	{
		m_EntryLocations[index] = static_cast<std::uint32_t>(m_Unbounded.size());
		m_Unbounded.push_back(index);
		return;
	}
	if (m_Root == InvalidIndex)
	{
		m_Root = AllocateNode();
		BuildNode(m_Root, &index, &index + 1, InvalidIndex);
		return;
	}
	auto leaf = m_Root;
	const auto envelope = FrustumEnvelope(entry.bounds);
	while (!m_Nodes[leaf].IsLeaf())
	{
		const auto& branch = m_Nodes[leaf];
		const auto& left = m_Nodes[branch.left];
		const auto& right = m_Nodes[branch.right];
		const auto leftCost = Area(Merge(left.bounds, envelope)) - Area(left.bounds);
		const auto rightCost = Area(Merge(right.bounds, envelope)) - Area(right.bounds);
		leaf = (leftCost < rightCost || (leftCost == rightCost && left.count <= right.count))
			? branch.left : branch.right;
	}
	auto& node = m_Nodes[leaf];
	if (node.count < LeafCapacity)
	{
		node.entries[node.count++] = index;
		m_EntryLocations[index] = leaf;
		RefitBranch(leaf);
		return;
	}
	std::array<EntryIndex, LeafCapacity + 1> split;
	std::copy(node.entries.begin(), node.entries.end(), split.begin());
	split.back() = index;
	const auto parent = node.parent;
	BuildNode(leaf, split.data(), split.data() + split.size(), parent);
	RefitBranch(parent);
}

void VansRenderBoundsIndex::Detach(EntryIndex index)
{
	const auto location = m_EntryLocations[index];
	if (!IsBounded(m_Entries[index]))
	{
		m_Unbounded[location] = m_Unbounded.back();
		m_EntryLocations[m_Unbounded.back()] = location;
		m_Unbounded.pop_back();
		return;
	}
	auto& leaf = m_Nodes[location];
	for (std::uint32_t i = 0; i < leaf.count; ++i)
	{
		if (leaf.entries[i] != index)
			continue;
		leaf.entries[i] = leaf.entries[--leaf.count];
		break;
	}
	if (leaf.count != 0)
	{
		RefitBranch(location);
		return;
	}
	const auto parentIndex = leaf.parent;
	m_FreeNodes.push_back(location);
	if (parentIndex == InvalidIndex)
	{
		m_Root = InvalidIndex;
		return;
	}
	const auto& parent = m_Nodes[parentIndex];
	const auto sibling = parent.left == location ? parent.right : parent.left;
	const auto ancestor = parent.parent;
	m_Nodes[sibling].parent = ancestor;
	if (ancestor == InvalidIndex)
		m_Root = sibling;
	else
	{
		auto& branch = m_Nodes[ancestor];
		(branch.left == parentIndex ? branch.left : branch.right) = sibling;
	}
	m_FreeNodes.push_back(parentIndex);
	RefitBranch(ancestor);
}

template<typename BoundsTest, typename EntryTest>
void VansRenderBoundsIndex::QueryNode(std::uint32_t nodeIndex, std::uint32_t categoryMask,
	const BoundsTest& testBounds, const EntryTest& testEntry, bool inside,
	std::vector<std::uint32_t>& sourceIndices) const
{
	using BoxRelation = VansRenderClipFrustum::BoxRelation;
	const Node& node = m_Nodes[nodeIndex];
	if ((node.categoryMask & categoryMask) == 0u)
		return;
	if (!inside)
	{
		const auto relation = testBounds(node.bounds);
		if (relation == BoxRelation::Outside)
			return;
		inside = relation == BoxRelation::Inside;
	}
	if (!node.IsLeaf())
	{
		QueryNode(node.left, categoryMask, testBounds, testEntry, inside, sourceIndices);
		QueryNode(node.right, categoryMask, testBounds, testEntry, inside, sourceIndices);
		return;
	}
	for (std::uint32_t i = 0; i < node.count; ++i)
	{
		const Entry& entry = m_Entries[node.entries[i]];
		if ((entry.categoryMask & categoryMask) != 0u && (inside || testEntry(entry)))
			sourceIndices.push_back(entry.sourceIndex);
	}
}

template<typename BoundsTest, typename EntryTest>
void VansRenderBoundsIndex::Query(std::uint32_t categoryMask, const BoundsTest& testBounds,
	const EntryTest& testEntry, std::vector<std::uint32_t>& sourceIndices, bool sortBySource) const
{
	sourceIndices.clear();
	for (std::uint32_t entryIndex : m_Unbounded)
	{
		const Entry& entry = m_Entries[entryIndex];
		if ((entry.categoryMask & categoryMask) != 0u)
			sourceIndices.push_back(entry.sourceIndex);
	}
	if (m_Root != InvalidIndex)
		QueryNode(m_Root, categoryMask, testBounds, testEntry, false, sourceIndices);
	if (sortBySource)
		std::sort(sourceIndices.begin(), sourceIndices.end());
}

void VansRenderBoundsIndex::QueryClipFrustum(const glm::mat4& worldToClip,
	std::uint32_t categoryMask, std::vector<std::uint32_t>& sourceIndices) const
{
	QueryClipFrustum(VansRenderClipFrustum(worldToClip), categoryMask, sourceIndices, true);
}

void VansRenderBoundsIndex::QueryClipFrustum(const VansRenderClipFrustum& frustum,
	std::uint32_t categoryMask, std::vector<std::uint32_t>& sourceIndices, bool sortBySource) const
{
	Query(categoryMask, [&](const VansRenderAABB& bounds) {
		return frustum.ClassifyAABB(bounds);
	}, [&](const Entry& entry) {
		// 无界条目保存在 m_Unbounded，不会到达空间索引叶子。
		return frustum.IntersectsOBB(entry.bounds.obb);
	}, sourceIndices, sortBySource);
}

void VansRenderBoundsIndex::QueryXZRadius(const glm::vec2& position, float radius,
	std::vector<std::uint32_t>& sourceIndices) const
{
	const double radiusSquared = static_cast<double>(radius) * radius;
	const auto withinDistance = [&](const VansRenderAABB& bounds) {
		const double dx = std::max({static_cast<double>(bounds.min.x) - position.x, 0.0,
			static_cast<double>(position.x) - bounds.max.x});
		const double dz = std::max({static_cast<double>(bounds.min.z) - position.y, 0.0,
			static_cast<double>(position.y) - bounds.max.z});
		return dx * dx + dz * dz <= radiusSquared;
	};
	using BoxRelation = VansRenderClipFrustum::BoxRelation;
	Query(0xffffffffu, [&](const VansRenderAABB& bounds) {
		return withinDistance(bounds) ? BoxRelation::Intersecting : BoxRelation::Outside;
	}, [&](const Entry& entry) {
		return withinDistance(entry.bounds.aabb);
	}, sourceIndices, true);
}
