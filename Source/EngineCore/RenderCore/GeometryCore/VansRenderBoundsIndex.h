#pragma once

#include "../VansRenderBounds.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace VansGraphics
{
	// Spatial index for conservative view queries. Results default to source order.
	class VansRenderBoundsIndex final
	{
	public:
		struct Entry
		{
			std::uint32_t sourceIndex = 0;
			VansRenderBounds bounds;
			bool hasBounds = false;
			std::uint32_t categoryMask = 0xffffffffu;
		};

		void Build(std::vector<Entry> entries);
		// Reuse unchanged topology; refit exact changed bounds/masks. Structural
		// changes rebuild the bounded/unbounded partition before any query.
		void Update(const std::vector<Entry>& entries);
		using EntryIndex = std::uint32_t;
		static constexpr EntryIndex InvalidIndex = UINT32_MAX;
		void ReserveAdditional(std::size_t count);
		EntryIndex Insert(const Entry& entry);
		void Replace(EntryIndex index, const Entry& entry);
		void Erase(EntryIndex index);
		bool Empty() const { return m_Root == InvalidIndex && m_Unbounded.empty(); }

		void QueryClipFrustum(const glm::mat4& worldToClip, std::uint32_t categoryMask,
			std::vector<std::uint32_t>& sourceIndices) const;
		void QueryClipFrustum(const VansRenderClipFrustum& frustum, std::uint32_t categoryMask,
			std::vector<std::uint32_t>& sourceIndices, bool sortBySource) const;
		void QueryXZRadius(const glm::vec2& position, float radius,
			std::vector<std::uint32_t>& sourceIndices) const;
		VansRenderAABB BoundedExtent() const;
		bool IntersectsAABB(const VansRenderAABB& bounds) const;
        // 只读查询的完整有界 AABB 输入；不包含派生树拓扑或渲染对象指针。
        std::vector<VansRenderAABB> CaptureBoundedAABBs() const;

	private:
		static constexpr std::size_t LeafCapacity = 8;
		struct Node
		{
			VansRenderAABB bounds;
			std::array<EntryIndex, LeafCapacity> entries{};
			std::uint32_t parent = InvalidIndex;
			std::uint32_t left = InvalidIndex;
			std::uint32_t right = InvalidIndex;
			std::uint32_t count = 0;
			std::uint32_t categoryMask = 0;
			bool IsLeaf() const { return left == InvalidIndex; }
		};

		std::uint32_t AllocateNode();
		void BuildNode(std::uint32_t nodeIndex, EntryIndex* first, EntryIndex* last, std::uint32_t parent);
		void Attach(EntryIndex index);
		void Detach(EntryIndex index);
		void RefitNode(std::uint32_t nodeIndex);
		void RefitBranch(std::uint32_t nodeIndex);
		bool IntersectsAABB(std::uint32_t nodeIndex, const VansRenderAABB& bounds) const;
		void RefitSubtree(std::uint32_t nodeIndex);
		template<typename BoundsTest, typename EntryTest>
		void Query(std::uint32_t categoryMask, const BoundsTest& testBounds,
			const EntryTest& testEntry, std::vector<std::uint32_t>& sourceIndices, bool sortBySource) const;
		template<typename BoundsTest, typename EntryTest>
		void QueryNode(std::uint32_t nodeIndex, std::uint32_t categoryMask,
			const BoundsTest& testBounds, const EntryTest& testEntry, bool inside,
			std::vector<std::uint32_t>& sourceIndices) const;

		std::vector<Entry> m_Entries;
		std::vector<std::uint32_t> m_EntryLocations;
		std::vector<EntryIndex> m_Unbounded;
		std::vector<EntryIndex> m_FreeEntries;
		std::vector<Node> m_Nodes;
		std::vector<std::uint32_t> m_FreeNodes;
		std::uint32_t m_Root = InvalidIndex;
	};
}
