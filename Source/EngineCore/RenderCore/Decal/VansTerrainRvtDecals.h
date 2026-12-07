#pragma once

#include "VansSplineDecalGeometry.h"
#include "../TerrainCore/VansTerrainRvtDiagnostics.h"
#include "../VansRenderRuntimeConfig.h"
#include "../VulkanCore/VansVKBuffer.h"
#include "../VulkanCore/VansVKImage.h"
#include "../../../../EngineAssets/Shaders/Terrain/PcgRvtDecalLayout.h"

#include <array>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

namespace VansGraphics
{
    class VansComputeShader;
    class VansGraphicsShader;
    class VansRenderNode;
    class VansVKCommandBuffer;
    class VansVKDevice;
    class VansVKGraphicsPipeline;
    struct GlobalStateData;
    struct VansRenderPassRuntimeInfo;
    struct VansRenderMaterialFrameData;
    struct VansRenderViewSnapshot;
    struct VansTerrainRvtRequest;

    int VansDecalSortPriority(const VansRenderNode& node, const VansRenderMaterialFrameData& materials);

    // Caches the terrain contribution of projected PCG splines by world tile.
    class VansTerrainRvtDecals final
    {
    public:
        // Ready includes a cold cache with no resident or requested pages.
        enum class RecordResult { Ready, Unavailable };

        explicit VansTerrainRvtDecals(VansVKDevice& device);
        ~VansTerrainRvtDecals();
        VansTerrainRvtDecals(const VansTerrainRvtDecals&) = delete;
        VansTerrainRvtDecals& operator=(const VansTerrainRvtDecals&) = delete;

        bool GrowFrameSlotsAtIdle(uint32_t frameSlots);
        void ShrinkFrameSlotsAtIdle(uint32_t frameSlots);
        RecordResult Record(VansVKCommandBuffer& command, uint32_t slot, float terrainSize, uint32_t baseAxis,
            VkDescriptorSetLayout globalLayout, VkDescriptorSet globalSet,
            VkDescriptorSetLayout terrainLayout, VkDescriptorSet terrainSet, VkDescriptorSet decalSet,
            std::vector<VansProjectedSplineDecalSource> sources,
            const VansRenderMaterialFrameData& materials, const VansRenderViewSnapshot& view,
            const glm::mat4& viewProjection, bool invalidateHeights,
            const std::vector<VansTerrainRvtRequest>& feedback);
        void FinishFrame(bool accepted);

        const VansProjectedSplineDecalPrograms& ProjectedPrograms() const { return m_ProjectedPrograms; }
        bool PrepareResolve(VansVKCommandBuffer& command, GlobalStateData state, const VansRenderPassRuntimeInfo& pass,
            VkDescriptorSetLayout globalLayout, VkDescriptorSetLayout decalLayout) const;
        void DrawResolve(VansVKCommandBuffer& command, uint32_t slot, GlobalStateData state,
            VkDescriptorSetLayout globalLayout, VkDescriptorSetLayout decalLayout,
            VkDescriptorSet globalSet, VkDescriptorSet decalSet) const;
        bool HasRoutes(uint32_t slot) const;
        VansVKImage* GetPhysicalAtlas() { return m_AtlasReady ? &m_Atlas : nullptr; }
        const std::vector<uint32_t>& GetFeedbackCoverage() const { return m_FeedbackCoverage; }
        uint64_t GetFeedbackCoverageGeneration() const { return m_FeedbackCoverageGeneration; }
        uint32_t GetFeedbackBaseAxis() const { return m_FeedbackBaseAxis; }
        void AppendDiagnostics(TerrainRvtDiagnostics& diagnostics, uint32_t slot) const;

    private:
        struct alignas(16) Recipe
        {
            glm::vec4 world{0.0f};
        };

        struct alignas(16) RouteTable
        {
            glm::vec4 domain{0.0f};
            glm::uvec4 config{0u};
            std::array<Recipe, PCG_RVT_DECAL_CAPACITY> pages{};
            std::array<glm::uvec2, PCG_RVT_DECAL_ROUTE_CAPACITY> entries{};
        };

        struct alignas(16) BakeTriangle
        {
            VansSplineDecalProjection projection;
            glm::vec4 fadeRange;
            glm::ivec4 material;
        };

        struct alignas(16) BakePage
        {
            glm::vec4 world;
            glm::uvec4 job;
        };

        static_assert(sizeof(Recipe) == 16);
        static_assert(sizeof(RouteTable) == 32 + PCG_RVT_DECAL_CAPACITY * sizeof(Recipe) +
            PCG_RVT_DECAL_ROUTE_CAPACITY * 8);
        static_assert(sizeof(BakeTriangle) == 96);
        static_assert(sizeof(BakePage) == 32);

        struct CachedTriangle
        {
            VansSplineDecalProjection projection;
            glm::vec2 minimum;
            glm::vec2 maximum;
            glm::vec3 volumeMinimum;
            glm::vec3 volumeMaximum;
        };

        struct Geometry
        {
            std::shared_ptr<const Vans::VansPcgSplineSurface> surface;
            glm::vec3 fadeRange;
            glm::vec2 minimum;
            glm::vec2 maximum;
            std::vector<CachedTriangle> triangles;
        };

        struct PhysicalPage
        {
            TerrainRvtPageInfo address;
            uint64_t lastUsed = 0;
            uint64_t bakedAt = 0;
            uint32_t baseAxis = 0;
            uint32_t contributorCount = 0;
            bool ready = false;
        };

        struct Frame
        {
            VansVKBuffer route;
            VansVKBuffer work;
            std::array<bool, PCG_RVT_DECAL_CAPACITY> used{};
            std::vector<TerrainRvtPageInfo> pages;
            std::vector<TerrainRvtPageInfo> requested;
            std::vector<TerrainRvtPageInfo> demand;
            uint32_t baseAxis = 0;
            uint32_t evicted = 0;
            VkDescriptorSet boundSet = VK_NULL_HANDLE;
            VkBuffer boundRoute = VK_NULL_HANDLE;
            glm::vec4 resolveUv{0.0f, 0.0f, 1.0f, 1.0f};
        };

        struct PagePlan
        {
            Recipe recipe;
            std::vector<BakeTriangle> triangles;
            glm::vec3 boundsMinimum;
            glm::vec3 boundsMaximum;
            uint32_t contributorCount = 0;
        };

        bool AllocatePool(VkDescriptorSetLayout globalLayout, VkDescriptorSetLayout terrainLayout);
        bool AllocateBakeSets(uint32_t frameSlots);
        void WriteBakeAtlasDescriptors(uint32_t firstSlot);
        void DestroyFrameResources(Frame& frame);
        bool EnsureBuffer(VansVKBuffer& buffer, VkDeviceSize bytes);
        void WriteDescriptorBindings(Frame& frame, VkDescriptorSet set);
        const Geometry& GetGeometry(const std::shared_ptr<const Vans::VansPcgSplineSurface>& surface);
        PagePlan PlanPage(const TerrainRvtPageInfo& address, float terrainSize, uint32_t baseAxis,
            const std::vector<VansProjectedSplineDecalSource>& sources,
            const VansRenderMaterialFrameData& materials);
        void BuildFeedbackCoverage(float terrainSize, uint32_t baseAxis,
            const std::vector<VansProjectedSplineDecalSource>& sources, const VansRenderMaterialFrameData& materials,
            uint64_t signature);
        void SelectFeedbackPages(Frame& frame, float terrainSize,
            const std::vector<VansTerrainRvtRequest>& feedback,
            const std::vector<VansProjectedSplineDecalSource>& sources, const VansRenderMaterialFrameData& materials);
        VansVKGraphicsPipeline* EnsureResolvePipeline(VansVKCommandBuffer& command, GlobalStateData& state,
            VkDescriptorSetLayout globalLayout, VkDescriptorSetLayout decalLayout) const;
        VkRect2D ResolveScissor(uint32_t slot, const VkViewport& viewport, const VkRect2D& passScissor) const;

        VansVKDevice& m_Device;
        const VansProjectedSplineDecalPrograms m_ProjectedPrograms;
        VansGraphicsShader* const m_Resolve;
        VansVKImage m_Atlas;
        VansComputeShader* m_Bake = nullptr;
        VkDescriptorSetLayout m_BakeLayout = VK_NULL_HANDLE;
        std::vector<VkDescriptorSet> m_BakeSets;
        std::array<Frame, VansCommandRecordingConfig::MaximumFramesInFlight> m_Frames;
        uint32_t m_FrameSlots;
        std::array<PhysicalPage, PCG_RVT_DECAL_CAPACITY> m_Pages{};
        std::unordered_map<const Vans::VansPcgSplineSurface*, Geometry> m_Geometry;
        std::unordered_map<uint32_t, PagePlan> m_Plans;
        std::vector<uint32_t> m_FeedbackCoverage;
        uint32_t m_FeedbackBaseAxis = 0;
        uint64_t m_FeedbackCoverageSignature = 0;
        uint64_t m_FeedbackCoverageGeneration = 0;
        uint64_t m_PlanSignature = 0;
        std::vector<uint32_t> m_RecordedPages;
        bool m_AllocationFailed = false;
        bool m_AtlasReady = false;
        bool m_TransitionRecorded = false;
    };
}
