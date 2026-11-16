#pragma once
#include "../../PcgCore/VansPcgBatchPlan.h"
#include "../GeometryCore/VansRenderBoundsIndex.h"
#include "VansGrassWorkset.h"
#include <functional>
#include <glm/mat4x4.hpp>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vulkan/vulkan_core.h>
namespace Vans { struct VansPcgResourcePlan; }
namespace VansGraphics
{
class VansScene;
class VansVKDevice;
class VansVegetationSystem;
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
    explicit VansVegetationCollection(std::shared_ptr<const Vans::VansPcgResourcePlan> resources = {})
        : m_RecipeResources(std::move(resources)) {}
    const std::shared_ptr<const Vans::VansPcgResourcePlan>& RecipeResources() const { return m_RecipeResources; }
    bool Apply(VansScene& scene,VansVKDevice& resourceDevice,const Vans::VansPcgBatchUpdate& update,
        std::string& error, std::shared_ptr<const Vans::VansPcgResourcePlan> recipeResources = {});
    // 树按树种全局驻留并分 LOD 绘制；草仍按区块距离驻留。
    bool UpdateResidency(VansScene& scene, VansVKDevice& resourceDevice,
        const glm::vec3& cameraPosition, const glm::mat4& worldToClip, uint32_t frameSlot, std::string& error);
    using TreeBatchKey=std::pair<std::shared_ptr<const Vans::VansPlantTypeAsset>,std::string>;
    using CellSources=std::map<Vans::VansPcgBatchKey,std::shared_ptr<const Vans::VansPcgBatchSource>>;
    using TreeSources=std::map<TreeBatchKey,std::shared_ptr<const Vans::VansPcgBatchSource>>;
    static TreeSources GroupTreeBatches(const CellSources& cells);
    static bool WithinDistance(const Vans::VansPcgBounds& roots, float cameraX, float cameraZ, float distance);
    void ForEach(const std::function<void(VansVegetationSystem&)>& visit) const;
    // 草按物种/变体派发和绘制；工作表只含相关 cell，待复制池也需录制。
    void ForEachViewRelevant(const std::function<void(VansVegetationSystem&)>& visit) const;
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
    std::string LastUpdateError() const { std::lock_guard<std::mutex> lock(m_StatusMutex);return m_LastUpdateError; }
private:
    std::shared_ptr<const Vans::VansPcgResourcePlan> m_RecipeResources;
    mutable std::mutex m_StatusMutex;
    std::string m_LastUpdateError;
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
        bool resident = false;
        bool viewRelevant = false;
    };
    struct GrassPool
    {
        std::shared_ptr<VansVegetationSystem> system;
        CellSources cells;
        GrassPoolLayout<std::pair<Vans::VansPcgBatchKey,uint32_t>> layout;
        bool viewRelevant = false;
    };
    using GrassCells = std::map<Vans::VansPcgBatchKey, GrassCell>;
    using GrassPoolKey = std::pair<TreeBatchKey,uint32_t>;
    using GrassPageKey = std::pair<Vans::VansPcgBatchKey,uint32_t>;
    using GrassPools = std::map<GrassPoolKey, GrassPool>;
    struct GrassPoolBuild;
    GrassPoolBuild BuildGrassPools(VansScene& scene, VansVKDevice& resourceDevice,
        const std::vector<GrassCell*>& indexedCells, const std::vector<std::uint32_t>& residentCells) const;
    GrassCells m_GrassCells;
    // Indexed pointers refer to the current map. PCG publication replaces both together.
    VansRenderBoundsIndex m_GrassBoundsIndex;
    std::vector<GrassCell*> m_IndexedGrassCells;
    std::vector<std::uint32_t> m_ResidentGrassCells;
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
