#pragma once
#include "../../PcgCore/VansPcgBatchPlan.h"
#include "../GeometryCore/VansRenderBoundsIndex.h"
#include "VansGrassWorkset.h"
#include <cstdint>
#include <functional>
#include <glm/mat4x4.hpp>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>
#include <vulkan/vulkan_core.h>
namespace Vans { struct VansPcgResourcePlan; struct VansWindSample; }
namespace VansGraphics
{
class VansScene;
class VansVKCommandBuffer;
class VansVKDevice;
class VansVegetationSystem;
class VansVegetationTileStreaming;
enum class VansVegetationBufferUse : uint8_t;
struct VansDirectionalLightGPU;
struct VansCameraDataGPU;
struct VansFrameSubmitNode;
struct GrassInstance;
struct GrassRenderConfig;
struct VansWorldShadowInput;
struct GIVoxelSource;
struct GIWorldBounds;
struct VansReflectionTreeBatch
{
    const VansVegetationSystem* system;
    VansRenderBoundsIndex bounds;
};

class VansVegetationCollection
{
public:
    explicit VansVegetationCollection(std::shared_ptr<const Vans::VansPcgResourcePlan> resources = {});
    ~VansVegetationCollection();
    const std::shared_ptr<const Vans::VansPcgResourcePlan>& RecipeResources() const { return m_RecipeResources; }
    bool Apply(VansScene& scene,VansVKDevice& resourceDevice,const Vans::VansPcgBatchUpdate& update,
        std::string& error, std::shared_ptr<const Vans::VansPcgResourcePlan> recipeResources = {});
    // 树按树种全局驻留并分 LOD 绘制；草仍按区块距离驻留。
    bool UpdateResidency(VansScene& scene, VansVKDevice& resourceDevice,
        const glm::vec3& cameraPosition, const glm::mat4& worldToClip, uint32_t frameSlot, std::string& error,
        bool wholeWorld = false);
    using TreeBatchKey=std::pair<std::shared_ptr<const Vans::VansPlantTypeAsset>,std::string>;
    using CellSources=std::map<Vans::VansPcgBatchKey,std::shared_ptr<const Vans::VansPcgBatchSource>>;
    using TreeSources=std::map<TreeBatchKey,std::shared_ptr<const Vans::VansPcgBatchSource>>;
    static TreeSources GroupTreeBatches(const CellSources& cells);
    static bool WithinDistance(const Vans::VansPcgBounds& roots, float cameraX, float cameraZ, float distance);
    void ForEach(const std::function<void(VansVegetationSystem&)>& visit) const;
    // 草按物种/变体派发和绘制；工作表只含相关 cell，待复制池也需录制。
    void ForEachViewRelevant(const std::function<void(VansVegetationSystem&)>& visit) const;
    void PrepareTreeTemporalTarget(VkImageView hints, uint64_t targetGeneration, uint32_t frameSlot) const;
    void RecordSimulation(VansVKCommandBuffer& command, uint32_t frameSlot, bool sameQueue,
        float deltaTime, const Vans::VansWindSample& wind, const VansDirectionalLightGPU* shadowLight,
        bool producesHZB, const VansCameraDataGPU& camera) const;
    void ResolveRecordedTransfers(bool submitted) const;
    enum class FrameAccess { SimulationAndDraw, Simulation, Draw };
    class FrameResources
    {
    public:
        void AppendTo(VansFrameSubmitNode& node, FrameAccess access) const;

    private:
        friend class VansVegetationCollection;
        struct Buffer
        {
            VkBuffer handle;
            VansVegetationBufferUse use;
        };
        std::vector<Buffer> m_Buffers;
    };
    FrameResources CollectFrameResources(uint32_t frameSlot) const;
    std::vector<VansReflectionTreeBatch> BuildReflectionTreeBatches() const;
    VansRenderBoundsIndex BuildTreeReceiverIndex() const;
    VansRenderBoundsIndex BuildReflectionGrassIndex() const;
    void VisitReflectionGrassCells(const VansRenderBoundsIndex& bounds, const glm::mat4& worldToClip,
        const std::function<void(const Vans::VansPcgBatchSource&, const Vans::VansPlantVariant&)>& visitor) const;
    static GrassInstance MakeGrassInstance(const Vans::VansPcgBatchSource& source,
        const Vans::VansPlantVariant& variant, const Vans::VansPcgPoint& point);
    static std::vector<GrassRenderConfig> ResolveGrassGeometry(VansScene& scene,
        const std::shared_ptr<const Vans::VansPlantTypeAsset>& plant, const Vans::VansPlantVariant& variant);
    // Only the near static tree domain contributes geometry; grass and distant planes receive GI.
    void CollectGIVoxelSources(VansScene& scene, std::vector<GIVoxelSource>& sources) const;
    void CollectFarGIVoxelSources(VansScene& scene, std::vector<GIVoxelSource>& sources) const;
    void CollectReflectionBakeGIVoxelSources(VansScene& scene, const GIWorldBounds& bounds,
        std::vector<GIVoxelSource>& sources) const;
    void CollectWorldShadowInput(VansWorldShadowInput& input) const;
    std::size_t BatchCount() const { return m_GrassPools.size()+m_TreeBatches.size(); }
    std::uint64_t Revision() const { return m_Revision; }
    bool HasNonresidentGrass() const { return m_ResidentGrassCells.size() != m_GrassCells.size(); }
    void VisitGrassPools(const std::function<void(const VansVegetationSystem&, const std::vector<GrassInstanceRange>&)>& visit) const;
    std::string LastUpdateError() const { std::lock_guard<std::mutex> lock(m_StatusMutex);return m_LastUpdateError; }
private:
    std::shared_ptr<const Vans::VansPcgResourcePlan> m_RecipeResources;
    mutable std::mutex m_StatusMutex;
    std::string m_LastUpdateError;
    std::unique_ptr<VansVegetationTileStreaming> m_TileStreaming;
    bool m_StreamPrefetchDirty=true;
    glm::vec2 m_StreamPrefetchCenter{};
    float m_MaximumGrassCellSize=0;
    std::uint64_t m_LateGrassTiles=0;
    struct Batch
    {
        std::shared_ptr<const Vans::VansPcgBatchSource> source;
        std::shared_ptr<VansVegetationSystem> system;
    };
    struct GrassCell
    {
        std::shared_ptr<const Vans::VansPcgBatchSource> source;
        Vans::VansPcgBounds roots;
        VansRenderAABB worldBounds;
        float exitDistance = 0;
        std::uint32_t viewTile = 0;
        bool resident = false;
        bool viewRelevant = false;
    };
    struct GrassPool
    {
        struct ViewPage
        {
            const GrassCell* cell;
            GrassInstanceRange range;
        };
        std::shared_ptr<VansVegetationSystem> system;
        CellSources cells;
        GrassPoolLayout<std::pair<Vans::VansPcgBatchKey,uint32_t>> layout;
        // 与本次 cell/map 发布一起重绑，逐帧不再用完整 PCG key 反查作者批次。
        std::vector<ViewPage> viewPages;
        bool viewRelevant = false;
    };
    using GrassCells = std::map<Vans::VansPcgBatchKey, GrassCell>;
    using GrassPoolKey = std::pair<TreeBatchKey,uint32_t>;
    using GrassPageKey = std::pair<Vans::VansPcgBatchKey,uint32_t>;
    using GrassPools = std::map<GrassPoolKey, GrassPool>;
    struct GrassPoolBuild;
    GrassPoolBuild BuildGrassPools(VansScene& scene, VansVKDevice& resourceDevice,
        const std::vector<GrassCell*>& indexedCells, const std::vector<std::uint32_t>& residentCells) const;
    std::uint64_t m_Revision = 0;
    bool m_WholeWorld = false;
    GrassCells m_GrassCells;
    // Indexed pointers refer to the current map. PCG publication replaces both together.
    VansRenderBoundsIndex m_GrassBoundsIndex;
    std::vector<GrassCell*> m_IndexedGrassCells;
    std::vector<std::uint32_t> m_ResidentGrassCells;
    struct GrassViewTile
    {
        VansRenderAABB bounds;
        bool unbounded = false;
        std::uint64_t visibleSerial = 0;
    };
    // 渲染粗格独立于作者存储；多个物种共享一次保守视锥判断。
    std::vector<GrassViewTile> m_GrassViewTiles;
    VansRenderBoundsIndex m_GrassViewTileIndex;
    std::uint64_t m_GrassViewSerial = 0;
    float m_MaximumGrassCullDistance = 0;
    GrassPools m_GrassPools;
    CellSources m_TreeCells;
    struct TreeGiCell
    {
        std::shared_ptr<const Vans::VansPcgBatchSource> source;
        Vans::VansPcgBounds roots;
        float admission=0,retention=0;
    };
    std::vector<TreeGiCell> m_TreeGiCells;
    VansRenderBoundsIndex m_TreeGiBoundsIndex;
    float m_MaximumTreeGiDistance=0.f;
    struct GiMembership
    {
        std::shared_ptr<const Vans::VansPcgBatchSource> source;
        std::vector<size_t> members;
    };
    mutable std::map<Vans::VansPcgBatchKey,GiMembership> m_GIPublishedTreeCells;
    std::optional<glm::vec3> m_GICameraPosition;
    std::optional<glm::vec3> m_GIRefreshedCamera;
    mutable bool m_GIRefreshNeeded=true;
    void RefreshGIVoxelSources(VansScene& scene);
    std::set<std::string> m_GIPendingRemovedSources;
    std::map<TreeBatchKey,Batch> m_TreeBatches;
    bool m_HasView = false;
    float m_CameraX = 0, m_CameraZ = 0;
};
}
