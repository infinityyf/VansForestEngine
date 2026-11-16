#include "VansRenderBoundsIndex.h"
#include "../../Util/VansProfiler.h"

#include <algorithm>
#include <limits>
#include <utility>

using namespace VansGraphics;

namespace
{
bool SameQueryBounds(const VansRenderBounds& a, const VansRenderBounds& b)
{
	// Exact comparisons: an epsilon could retain a caster outside a frustum edge.
	return a.valid == b.valid && a.obb.valid == b.obb.valid &&
		a.aabb.min == b.aabb.min && a.aabb.max == b.aabb.max &&
		a.obb.center == b.obb.center && a.obb.axisX == b.obb.axisX &&
		a.obb.axisY == b.obb.axisY && a.obb.axisZ == b.obb.axisZ &&
		a.obb.halfExtent == b.obb.halfExtent;
}

bool Overlaps(const VansRenderAABB& a, const VansRenderAABB& b)
{
	return glm::all(glm::lessThanEqual(a.min, b.max)) &&
		glm::all(glm::greaterThanEqual(a.max, b.min));
}
}

bool VansRenderBoundsIndex::IntersectsAABB(const VansRenderAABB& bounds) const
{
	return !m_Nodes.empty() && bounds.IsValid() && IntersectsAABB(0, bounds);
}

bool VansRenderBoundsIndex::IntersectsAABB(std::uint32_t nodeIndex, const VansRenderAABB& bounds) const
{
	const Node& node = m_Nodes[nodeIndex];
	if (!Overlaps(node.bounds, bounds)) return false;
	if (!node.leaf)
		return IntersectsAABB(node.left, bounds) || IntersectsAABB(node.right, bounds);
	for (std::uint32_t i = node.begin; i < node.end; ++i)
		if (Overlaps(m_Entries[m_Bounded[i]].bounds.aabb, bounds)) return true;
	return false;
}

void VansRenderBoundsIndex::Update(const std::vector<Entry>& entries)
{
	bool rebuild = entries.size() != m_Entries.size();
	for (std::size_t i = 0; !rebuild && i < entries.size(); ++i)
	{
		const Entry& a = entries[i];
		const Entry& b = m_Entries[i];
		rebuild = a.sourceIndex != b.sourceIndex ||
			(a.hasBounds && a.bounds.IsValid()) != (b.hasBounds && b.bounds.IsValid());
	}
	if (rebuild)
	{
		VANS_PROFILE_SCOPE("BoundsIndex::Rebuild", Vans::ProfileCategory::RenderPrepare);
		Build(entries);
		return;
	}
	bool changed = false;
	for (std::size_t i = 0; i < entries.size(); ++i)
	{
		const Entry& a = entries[i];
		const Entry& b = m_Entries[i];
		if (a.hasBounds != b.hasBounds || a.categoryMask != b.categoryMask ||
			!SameQueryBounds(a.bounds, b.bounds))
		{
			m_Entries[i] = a;
			changed = true;
		}
	}
	if (changed)
	{
		VANS_PROFILE_SCOPE("BoundsIndex::Refit", Vans::ProfileCategory::RenderPrepare);
		RefitNodes();
	}
}

void VansRenderBoundsIndex::RefitNodes()
{
	// BuildNode appends parents before children, so reverse order is bottom-up.
	for (std::size_t i = m_Nodes.size(); i > 0; --i)
	{
		Node& node = m_Nodes[i - 1];
		node.bounds = {};
		node.categoryMask = 0;
		if (node.leaf)
		{
			for (std::uint32_t j = node.begin; j < node.end; ++j)
			{
				const Entry& entry = m_Entries[m_Bounded[j]];
				node.bounds.min = glm::min(node.bounds.min, entry.bounds.aabb.min);
				node.bounds.max = glm::max(node.bounds.max, entry.bounds.aabb.max);
				node.categoryMask |= entry.categoryMask;
			}
		}
		else
		{
			const Node& left = m_Nodes[node.left];
			const Node& right = m_Nodes[node.right];
			node.bounds.min = glm::min(left.bounds.min, right.bounds.min);
			node.bounds.max = glm::max(left.bounds.max, right.bounds.max);
			node.categoryMask = left.categoryMask | right.categoryMask;
		}
	}
}

void VansRenderBoundsIndex::Build(std::vector<Entry> entries)
{
	m_Entries = std::move(entries);
	m_Bounded.clear();
	m_Unbounded.clear();
	m_Nodes.clear();
	m_Bounded.reserve(m_Entries.size());
	m_Unbounded.reserve(m_Entries.size());
	for (std::uint32_t i = 0; i < m_Entries.size(); ++i)
	{
		const Entry& entry = m_Entries[i];
		if (entry.hasBounds && entry.bounds.IsValid())
			m_Bounded.push_back(i);
		else
			m_Unbounded.push_back(i);
	}
	m_Nodes.reserve(m_Bounded.size() * 2);
	if (!m_Bounded.empty())
		BuildNode(0, static_cast<std::uint32_t>(m_Bounded.size()));
}

std::uint32_t VansRenderBoundsIndex::BuildNode(std::uint32_t begin, std::uint32_t end)
{
	Node node;
	node.begin = begin;
	node.end = end;
	glm::vec3 centroidMin((std::numeric_limits<float>::max)());
	glm::vec3 centroidMax(-(std::numeric_limits<float>::max)());
	for (std::uint32_t i = begin; i < end; ++i)
	{
		const VansRenderAABB& bounds = m_Entries[m_Bounded[i]].bounds.aabb;
		node.categoryMask |= m_Entries[m_Bounded[i]].categoryMask;
		node.bounds.min = glm::min(node.bounds.min, bounds.min);
		node.bounds.max = glm::max(node.bounds.max, bounds.max);
		const glm::vec3 center = (bounds.min + bounds.max) * 0.5f;
		centroidMin = glm::min(centroidMin, center);
		centroidMax = glm::max(centroidMax, center);
	}
	const std::uint32_t index = static_cast<std::uint32_t>(m_Nodes.size());
	m_Nodes.push_back(node);
	if (end - begin <= 8)
	{
		m_Nodes[index].leaf = true;
		return index;
	}
	const glm::vec3 extent = centroidMax - centroidMin;
	int axis = 0;
	if (extent.y > extent.x) axis = 1;
	if (extent.z > extent[axis]) axis = 2;
	const std::uint32_t middle = begin + (end - begin) / 2;
	std::nth_element(m_Bounded.begin() + begin, m_Bounded.begin() + middle,
		m_Bounded.begin() + end, [&](std::uint32_t a, std::uint32_t b)
		{
			const VansRenderAABB& left = m_Entries[a].bounds.aabb;
			const VansRenderAABB& right = m_Entries[b].bounds.aabb;
			return left.min[axis] + left.max[axis] < right.min[axis] + right.max[axis];
		});
	const std::uint32_t left = BuildNode(begin, middle);
	const std::uint32_t right = BuildNode(middle, end);
	m_Nodes[index].left = left;
	m_Nodes[index].right = right;
	return index;
}

template<typename BoundsTest, typename EntryTest>
void VansRenderBoundsIndex::QueryNode(std::uint32_t nodeIndex, std::uint32_t categoryMask,
	const BoundsTest& testBounds, const EntryTest& testEntry,
	std::vector<std::uint32_t>& sourceIndices) const
{
	const Node& node = m_Nodes[nodeIndex];
	if ((node.categoryMask & categoryMask) == 0u || !testBounds(node.bounds))
		return;
	if (!node.leaf)
	{
		QueryNode(node.left, categoryMask, testBounds, testEntry, sourceIndices);
		QueryNode(node.right, categoryMask, testBounds, testEntry, sourceIndices);
		return;
	}
	for (std::uint32_t i = node.begin; i < node.end; ++i)
	{
		const Entry& entry = m_Entries[m_Bounded[i]];
		if ((entry.categoryMask & categoryMask) != 0u && testEntry(entry))
			sourceIndices.push_back(entry.sourceIndex);
	}
}

template<typename BoundsTest, typename EntryTest>
void VansRenderBoundsIndex::Query(std::uint32_t categoryMask, const BoundsTest& testBounds,
	const EntryTest& testEntry, std::vector<std::uint32_t>& sourceIndices) const
{
	sourceIndices.clear();
	for (std::uint32_t entryIndex : m_Unbounded)
	{
		const Entry& entry = m_Entries[entryIndex];
		if ((entry.categoryMask & categoryMask) != 0u)
			sourceIndices.push_back(entry.sourceIndex);
	}
	if (!m_Nodes.empty())
		QueryNode(0, categoryMask, testBounds, testEntry, sourceIndices);
	std::sort(sourceIndices.begin(), sourceIndices.end());
}

void VansRenderBoundsIndex::QueryClipFrustum(const glm::mat4& worldToClip,
	std::uint32_t categoryMask, std::vector<std::uint32_t>& sourceIndices) const
{
	const VansRenderClipFrustum frustum(worldToClip);
	Query(categoryMask, [&](const VansRenderAABB& bounds) {
		return frustum.IntersectsAABB(bounds.min, bounds.max);
	}, [&](const Entry& entry) {
		return frustum.Intersects(entry.bounds);
	}, sourceIndices);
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
	Query(0xffffffffu, withinDistance, [&](const Entry& entry) {
		return withinDistance(entry.bounds.aabb);
	}, sourceIndices);
}
