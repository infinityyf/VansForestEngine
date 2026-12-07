#pragma once

#include "VansGISettings.h"
#include "VansGIWorldProbeKey.h"
#include "VansGIWorldData.h"
#include "VansLayoutConstraints.h"
#include "../../../../EngineAssets/Shaders/GI/GIProbeLayoutBindings.h"
#include "../GeometryCore/VansSceneGeometrySnapshot.h"
#include "../VansRenderBounds.h"
#include <array>
#include <memory>
#include <map>
#include <optional>

namespace VansGraphics
{
    class VansRenderBoundsIndex;
    constexpr uint32_t GIInvalidAddress = UINT32_MAX;
    constexpr uint32_t GIMaxLayoutDepth = 24u;
    constexpr uint32_t GILeafAddressBit = 0x80000000u;

    struct alignas(16) GIProbeLayoutRegion
    {
        glm::vec4 volumeMinAndRootSpacing{};
        glm::vec4 volumeSizeAndBias{};
        glm::uvec4 rootDimensionsAndOffset{};
        glm::uvec4 metadata{}; // 最大深度、作者 stableId、物理位置首址、物理位置数量。
    };
    struct alignas(16) GIProbeLayoutNode
    {
        // x：子节点首址，或带高位标记的叶地址；yzw：分割面的世界坐标位模式。
        // 直接比较上传的分割面，避免反复归一化造成边界错侧。
        glm::uvec4 addressAndSplit{GIInvalidAddress, 0u, 0u, 0u};
        glm::uvec4 lighting{GIInvalidAddress, GIInvalidAddress, 0u, 0u}; // 父层记录、父节点、邻域覆盖记录（索引加一）、保留。
        bool IsBranch() const { return (addressAndSplit.x & GILeafAddressBit) == 0u; }
        uint32_t LeafAddress() const
        { return IsBranch() || addressAndSplit.x == GIInvalidAddress ? GIInvalidAddress : addressAndSplit.x & ~GILeafAddressBit; }
        void SetLeaf(uint32_t leaf) { addressAndSplit.x = GILeafAddressBit | leaf; }
        void SetBranch(uint32_t firstChild, glm::vec3 split)
        { addressAndSplit = glm::uvec4(firstChild, glm::floatBitsToUint(split)); }
    };
    struct alignas(16) GIProbeLayoutCell
    {
        glm::vec4 minimumAndSpacing{};
        std::array<uint32_t, 8> probes{};
        glm::uvec4 metadata{}; // 区域、深度、粗邻居面位掩码、插值模板（无约束时为无效地址）。
    };
    struct alignas(16) GIProbeLayoutPosition
    {
        glm::vec4 positionAndSpacing{};
        glm::uvec4 metadata{}; // x：区域；y：局部可见性距离上限；z：独立父层源标记；w：父层深度。
    };
    struct alignas(16) GIProbeLayoutStencil
    {
        // 每行对应一个真实探针，每列对应原几何角点；模板可由不同叶共享。
        std::array<float, 64> weights{};
    };
    static_assert(sizeof(GIProbeLayoutRegion) == 64 && sizeof(GIProbeLayoutNode) == 32);
    static_assert(sizeof(GIProbeLayoutCell) == 64 && sizeof(GIProbeLayoutPosition) == 32);
    static_assert(sizeof(GIProbeLayoutStencil) == 256);

    struct GIProbeLayoutStats
    {
        uint64_t rootCellCount = 0, demandedRootCount = 0;
        uint64_t rejectedPositions = 0, acceptedSplits = 0, balancingSplits = 0;
        uint64_t unsupportedLeaves = 0, transitionFaces = 0;
        uint64_t constrainedPositions = 0;
        uint64_t parentCells = 0, parentPositions = 0, coverageSplits = 0;
        float finestSpacing = 0.0f, coarsestSpacing = 0.0f;
    };

    // 布局发布时复制一次的不可变位置数据，可跨线程读取，不持有 GPU 资源。
    struct GIProbeLayoutSnapshot
    {
        std::vector<GIProbeLayoutRegion> regions;
        std::vector<GIProbeLayoutPosition> positions;
    };

    // 几何派生布局，不持有 GPU、编辑器、Reflection 或保存文件。
    // 粗细边界约束在构建时消元；运行时仅对最多八个真实探针加权，不混合不同原点的距离矩。
    class VansGIProbeLayout
    {
    public:
        bool Build(const std::vector<GIResolvedRegion>& regions, const GIProbePlacementSettings& settings,
            const VansSceneGeometrySnapshot& geometry, const IVansLayoutConstraints* constraints,
            std::string& error, bool fixedWorld = false, const VansRenderBoundsIndex* receivers = nullptr);
        bool BuildFixedWorld(const GIResolvedRegion& domain, const VansGIFixedWorldSettings& settings,
            const VansSceneGeometrySnapshot& geometry, const IVansLayoutConstraints* constraints,
            uint64_t sceneEpoch, std::string& error, const VansRenderBoundsIndex* receivers = nullptr);
        // 复用空间表时只重生场景身份；失败保持原布局与键不变。
        bool RebindFixedWorldEpoch(uint64_t sceneEpoch, std::string& error);
        uint64_t RetainedBytes() const;
        const std::vector<VansGIWorldProbeKey>& WorldKeys() const { return *m_WorldKeys; }
        bool IsFixedWorld() const { return m_Data->m_IsFixedWorld; }
        const std::map<std::array<uint32_t,3>,uint32_t>& FixedRoots() const { return m_Data->m_FixedRoots; }
        uint32_t LocateLeaf(uint32_t region, const glm::vec3& position, uint32_t* visitedNodes = nullptr) const;
        uint32_t LocateNode(uint32_t region, const glm::vec3& position, uint32_t* visitedNodes = nullptr) const;
        const std::vector<GIProbeLayoutRegion>& Regions() const { return m_Data->m_Regions; }
        const std::vector<uint32_t>& Roots() const { return m_Data->m_Roots; }
        const std::vector<GIProbeLayoutNode>& Nodes() const { return m_Data->m_Nodes; }
        const std::vector<GIProbeLayoutCell>& Leaves() const { return m_Data->m_Leaves; }
        const std::vector<GIProbeLayoutCell>& ParentCells() const { return m_Data->m_ParentCells; }
        const std::vector<GIProbeLayoutPosition>& Positions() const { return m_Data->m_Positions; }
        const std::vector<std::array<uint32_t, 6>>& CoarseNeighbors() const { return m_Data->m_CoarseNeighbors; }
        const std::vector<GIProbeLayoutStencil>& Stencils() const { return m_Data->m_Stencils; }
        const GIProbeLayoutStats& Stats() const { return m_Data->m_Stats; }
        std::shared_ptr<const GIProbeLayoutSnapshot> CapturePositionSnapshot() const;
    private:
        // 仅候选构建器写入新 storage；已发布布局与缓存只共享读取。
        struct SpatialData
        {
            std::vector<GIProbeLayoutRegion> m_Regions;
            std::vector<uint32_t> m_Roots;
            std::vector<GIProbeLayoutNode> m_Nodes;
            std::vector<GIProbeLayoutCell> m_Leaves;
            std::vector<GIProbeLayoutCell> m_ParentCells;
            std::vector<GIProbeLayoutPosition> m_Positions;
            std::vector<std::array<uint32_t, 6>> m_CoarseNeighbors;
            std::vector<GIProbeLayoutStencil> m_Stencils;
            GIProbeLayoutStats m_Stats;
            bool m_IsFixedWorld = false;
            std::map<std::array<uint32_t,3>,uint32_t> m_FixedRoots;
        };
        std::shared_ptr<SpatialData> m_Data = std::make_shared<SpatialData>();
        std::shared_ptr<const std::vector<VansGIWorldProbeKey>> m_WorldKeys =
            std::make_shared<const std::vector<VansGIWorldProbeKey>>();
    };

    // 完整构建输入由各 owner 捕获；不以路径、指针或近似 hash 决定命中。
    struct VansGIFixedWorldLayoutInputs
    {
        GIResolvedRegion domain;
        VansGIFixedWorldSettings settings;
        VansSceneGeometrySnapshot geometry;
        std::vector<VansRenderAABB> receivers;
        std::optional<GIWorldLayoutSnapshot> constraints;
        bool Equals(const VansGIFixedWorldLayoutInputs& other) const;
        uint64_t RetainedBytes() const;
    private:
        friend class VansGIFixedWorldLayoutCache;
        bool EqualsUsingOpaque(const VansGIFixedWorldLayoutInputs& other,
            const std::vector<VansGeometryTriangle>& opaque) const;
    };

    // 一个成功发布结果；只共享不可变空间表，不持有 Vulkan 或可变场景对象。
    class VansGIFixedWorldLayoutCache
    {
    public:
        static constexpr uint64_t MaximumRetainedBytes = 2ull * 1024ull * 1024ull * 1024ull;
        bool TryReuse(const VansGIFixedWorldLayoutInputs& inputs, uint64_t sceneEpoch,
            VansGIProbeLayout& output, std::string& error) const;
        // 只能由完整资源事务成功后的消费者调用；拒绝项不替换当前成功结果。
        bool Publish(VansGIFixedWorldLayoutInputs&& inputs, const VansGIProbeLayout& layout,
            uint64_t* requestedBytes = nullptr) noexcept;
        void Clear() { m_Entry.reset(); m_RetainedBytes = 0; }
        uint64_t RetainedBytes() const { return m_RetainedBytes; }
    private:
        struct Entry
        {
            VansGIFixedWorldLayoutInputs inputs; // opaque 查询已消费为空，比较值由下列唯一数组拥有。
            std::vector<VansGeometryTriangle> opaque;
            VansGIProbeLayout layout;
        };
        std::optional<Entry> m_Entry;
        uint64_t m_RetainedBytes = 0;
    };

    // 区域/滚动/驻留状态与只读拓扑使用独立地址域；不为采样快照复制几何拓扑。
    struct VansGIProbeLayoutGPUData
    {
        std::vector<glm::uvec4> state;
        // 规则网格同样提供合法的只读空绑定。
        std::vector<glm::uvec4> topology{glm::uvec4(0)};
    };

    VansGIProbeLayoutGPUData BuildGIProbeLayoutGPUData(
        const std::vector<GIResolvedRegion>& regions, const VansGIProbeLayout* layout);
}
