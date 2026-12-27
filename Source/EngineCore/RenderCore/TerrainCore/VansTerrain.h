#pragma once

#include "VansTerrainLod.h"
#include "VansTerrainRvt.h"
#include "../VulkanCore/VansVKDevice.h"
#include "../VulkanCore/VansTexture.h"
#include "../VulkanCore/VansMesh.h"
#include "../VulkanCore/VansShader.h"
#include "../VulkanCore/VansVKBuffer.h"
#include "../VulkanCore/VansVKCommandBuffer.h"
#include "../VulkanCore/VansDescriptorSetLayouts.h"
#include "../../TerrainCore/VansTerrainAsset.h"
#include "../../TerrainCore/VansTerrainInteraction.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace VansGraphics
{
    struct TerrainLayerConfig
    {
        VansTexture* albedo = nullptr;
        VansTexture* normal = nullptr;
        VansTexture* roughness = nullptr;
        float tiling = 64.0f;
    };

    struct TerrainConfig
    {
        Vans::VansAssetGuid assetGuid;
        std::shared_ptr<const Vans::VansTerrainAsset> asset;
        std::vector<TerrainLayerConfig> layers;
    };

    struct alignas(16) TerrainParamsGPU
    {
        glm::ivec4 layerCountPacked;
        float tilingFactors[TERRAIN_MAX_LAYERS * 4];
        glm::vec4 heightfieldParams; // x=terrainSize, y=maxHeight, z=heightOffset, w=patchGridResolution
    };

    static_assert(sizeof(TerrainParamsGPU) == 160,
        "Terrain params UBO size must match std140");

    struct alignas(16) TerrainTessellationParamsGPU
    {
        float maxTessLevel;
        float tessDistance;
        float targetEdgePixels;
        float padding;
    };

    struct alignas(16) TerrainMaterialParamsGPU
    {
        float heightDetailStrength = 0.03f;
        float fadeStart = 0.7f;
        float ambientOcclusionFloor = 0.0f;
        float padding = 0.0f;
    };

    static_assert(sizeof(TerrainMaterialParamsGPU) == 16, "Terrain material UBO must match std140");

    struct TerrainInstanceData
    {
        glm::vec2 offset;
        float scale = 1.0f;
        uint32_t edgeFlags = 0;
        glm::vec2 morphRange = glm::vec2(0.0f);
        glm::vec2 heightBounds = glm::vec2(0.0f);
    };

    struct alignas(16) TerrainInteractionParamsGPU
    {
        glm::vec4 worldRect{0.0f};
        glm::uvec4 channels{0u};
        glm::vec4 response{0.0f}; // albedo/normal strength, 位移上限(米), 边缘渐隐(米)
        glm::vec4 heightWeights{0.0f};
        glm::vec4 heightFade{0.0f}; // 世界距离 start/end
    };
    static_assert(sizeof(TerrainInteractionParamsGPU)==80, "Terrain interaction std140 ABI");

    struct TerrainPatchVertex
    {
        uint16_t position[3];
        uint16_t uv[2];
        uint16_t normal[3];
    };

    class VansTerrain
    {
    public:
        VansTerrain() = default;
        ~VansTerrain();

        void Init(VansVKDevice* device, const TerrainConfig& config);
        // The backend must retire this slot before any terrain CPU uploads.
        void Update(uint32_t frameSlot, const glm::vec3& cameraPosition, const glm::mat4& viewProjection,
            glm::uvec2 viewport = glm::uvec2(0));
        void IncludeHeightUploadBounds(uint32_t x, uint32_t y, uint32_t width, uint32_t height,
            const std::vector<std::uint8_t>& bytes);
        void UpdateInteraction(uint32_t frameSlot, const Vans::VansTerrainInteraction& input);
        const std::vector<VansSubmitResourceAccess>& InteractionReadResources() const { return m_InteractionReads; }
        struct InteractionView
        {
            VkDescriptorBufferInfo parameters;
            VkDescriptorImageInfo textures[3];
            std::uint64_t identity;
        };
        InteractionView GetInteractionView(uint32_t slot) const;

        void Draw(VansVKCommandBuffer& cmd, GlobalStateData& globalState,
            std::vector<VkDescriptorSetLayout>& layouts, std::vector<VkDescriptorSet>& sets);
        void DrawShadow(VansVKCommandBuffer& cmd, GlobalStateData& globalState,
            std::vector<VkDescriptorSetLayout>& layouts, std::vector<VkDescriptorSet>& sets);
        void DrawWorldShadow(VansVKCommandBuffer& cmd,GlobalStateData state,VansGraphicsShader& shader,const glm::mat4& viewProjection,const glm::mat4& tileViewProjection,
            std::vector<VkDescriptorSetLayout> layouts,std::vector<VkDescriptorSet> sets);
        bool RecordWorldGrid(VansVKCommandBuffer& cmd, GlobalStateData state, VansGraphicsShader& shader,
            const glm::mat4& viewProjection, const glm::mat4& cullViewProjection,
            std::vector<VkDescriptorSetLayout> layouts, std::vector<VkDescriptorSet> sets);
        bool RecordRegionUpload(
            VansVKCommandBuffer& cmd,
            std::uint32_t textureIndex,
            std::uint32_t x,
            std::uint32_t y,
            std::uint32_t width,
            std::uint32_t height,
            const std::vector<std::uint8_t>& bytes);
        void SetRvtSettings(const Vans::VansTerrainRvtSettings& settings) { m_Rvt.RequestSettings(settings); }
        std::shared_ptr<const TerrainRvtDiagnostics> GetRvtDiagnostics() const { return m_Rvt.GetDiagnostics(); }
        void RecordRvt(VansVKCommandBuffer& cmd, uint32_t frameSlot, const VansTerrainRvtDemand& demand);
        void DisableRvtForFrame(uint32_t slot, const char* message) { m_Rvt.DisableForFrame(slot, message); }
        void FinishRvtFrame(bool accepted) { m_Rvt.FinishFrame(accepted); }
        TerrainRvtDiagnostics* PendingRvtDiagnostics() { return m_Rvt.PendingDiagnostics(); }
        VansVKImage* GetRvtPhysicalImage(bool surface) { return m_Rvt.GetPhysicalImage(surface); }

        VansTexture* GetHeightMap() const { return m_HeightMap; }
        VansTexture* GetSplatmap(std::uint32_t index) const { return index == 0 ? m_Splatmap0 : index == 1 ? m_Splatmap1 : nullptr; }
        Vans::VansAssetGuid GetAssetGuid() const { return m_AssetGuid; }
        const std::shared_ptr<const Vans::VansTerrainAsset>& GetAssetSnapshot() const { return m_AssetSnapshot; }
        float GetTerrainSize() const { return m_TerrainSize; }
        float GetMaxHeight() const { return m_MaxHeight; }
        float GetHeightOffset() const { return m_HeightOffset; }
		const Vans::VansTerrainWetSurfaceSettings& GetWetSurfaceSettings() const { return m_WetSurface; }
		const Vans::VansTerrainPuddleSettings& GetPuddleSettings() const { return m_Puddle; }

        bool IsTessellationEnabled() const { return m_EnableTessellation; }
        float GetTessellationDistance() const { return m_TessellationDistance; }
        float GetMaxTessellationLevel() const { return m_MaxTessellationLevel; }
        float GetTessellationTargetPixels() const { return m_TessellationTargetPixels; }
        float GetLodBaseDistance() const { return m_LodBaseDistance; }
        float GetLodRangeRatio() const { return m_LodRangeRatio; }
        float GetMorphStartRatio() const { return m_MorphStartRatio; }

        void SetTessellationEnabled(bool value);
        void SetTessellationDistance(float value);
        void SetMaxTessellationLevel(float value);
        void SetTessellationTargetPixels(float value);
        void SetLodBaseDistance(float value);
        void SetLodRangeRatio(float value);
        void SetMorphStartRatio(float value);

        bool IsHeightDetailEnabled() const { return m_EnableHeightDetail; }
        float GetHeightDetailStrength() const { return m_HeightDetailStrength; }
        float GetHeightDetailFadeStart() const { return m_HeightDetailFadeStart; }

        void SetAmbientOcclusionFloor(float value);
        float GetAmbientOcclusionFloor() const { return m_AmbientOcclusionFloor; }
        void SetHeightDetailEnabled(bool value);
        void SetHeightDetailStrength(float value);
        void SetHeightDetailFadeStart(float value);
        void SetWetSurfaceResponse(
            float albedoScale,
            float roughness);
        void SetPuddleResponse(const Vans::VansTerrainPuddleSettings& puddle);

        VkDescriptorSetLayout m_DescriptorSetLayout = VK_NULL_HANDLE;
        std::vector<VkDescriptorSet> m_DescriptorSets;

    private:
        struct InteractionImageBinding
        {
            VkDescriptorImageInfo descriptor{};
            VkImage image = VK_NULL_HANDLE;
            std::uint64_t generation = 0;

            bool operator==(const InteractionImageBinding& other) const
            {
                return image == other.image && generation == other.generation &&
                    descriptor.imageView == other.descriptor.imageView &&
                    descriptor.sampler == other.descriptor.sampler &&
                    descriptor.imageLayout == other.descriptor.imageLayout;
            }
        };

        struct TerrainFrameResources
        {
            VansVKBuffer instances;
            VansVKBuffer tessellationParams;
            VansVKBuffer materialParams;
            VansVKBuffer interactionParams;
            TerrainInteractionParamsGPU interaction;
            std::array<InteractionImageBinding, 3> interactionImages;
            uint32_t instanceCapacity = 0;
            uint32_t farCount = 0;
            uint32_t nearCount = 0;
            uint32_t shadowOffset = 0;
            uint32_t shadowCount = 0;
        };

        void ValidateConfig(const TerrainConfig& config) const;
        void ConfigureLodSelector();
        void BuildHeightBounds();
        void UpdateParentHeightBounds();
        glm::vec2 PatchHeightBounds(const TerrainLodPatch& patch) const;
        void BuildPatchMesh();
        void EnsureInstanceBufferCapacity(TerrainFrameResources& frame, uint32_t requiredCapacity);
        TerrainInstanceData BuildInstanceData(const TerrainLodPatch& patch) const;
        void UpdateFrameParameters(TerrainFrameResources& frame);

        VansVKDevice* m_Device = nullptr;
        Vans::VansAssetGuid m_AssetGuid;
        std::shared_ptr<const Vans::VansTerrainAsset> m_AssetSnapshot;

        VansTexture* m_HeightMap = nullptr;
        VansTexture* m_Splatmap0 = nullptr;
        VansTexture* m_Splatmap1 = nullptr;
        std::array<VansTexture*, TERRAIN_MAX_LAYERS> m_LayerAlbedos{};
        std::array<VansTexture*, TERRAIN_MAX_LAYERS> m_LayerNormals{};
        std::array<VansTexture*, TERRAIN_MAX_LAYERS> m_LayerRoughness{};
        uint32_t m_LayerCount = 0;

        VansVKBuffer m_ParamsUBO;
        std::array<TerrainFrameResources, VansCommandRecordingConfig::MaximumFramesInFlight> m_FrameResources;
        uint32_t m_PreparedFrameSlot = 0;
        std::vector<VansSubmitResourceAccess> m_InteractionReads;
        float m_InteractionHeightPadding = 0.0f;
        std::string m_InteractionError;

        VansMesh* m_BasePatchMesh = nullptr;
        std::vector<VkVertexInputAttributeDescription> m_TerrainInstanceInputAttributeDescriptions;
        std::vector<VkVertexInputBindingDescription> m_TerrainInstanceInputBindingDescriptions;
        std::vector<VkVertexInputAttributeDescription> m_TessVertexInputAttributeDescriptions;

        VansGraphicsShader* m_TerrainShader = nullptr;
        VansGraphicsShader* m_TerrainShadowShader = nullptr;
        VansGraphicsShader* m_TerrainTessShader = nullptr;

        std::vector<TerrainInstanceData> m_InstanceDataCPU;
        std::vector<TerrainInstanceData> m_FarInstanceScratch;
        std::vector<TerrainInstanceData> m_NearInstanceScratch;
        std::vector<TerrainInstanceData> m_ShadowInstanceScratch;
        std::vector<TerrainLodPatch> m_SelectedPatches;

        VansTerrainLodSelector m_LodSelector;
        struct HeightRange
        {
            uint16_t minimum = UINT16_MAX;
            uint16_t maximum = 0u;
            void Include(uint16_t lo, uint16_t hi);
        };
        std::vector<std::vector<HeightRange>> m_HeightBounds;
        uint32_t m_HeightBoundGrid = 1u;
        uint32_t m_HeightBoundCellLevel = 0u;
        VansTerrainRvt m_Rvt;
        float m_TerrainSize = 1024.0f;
        float m_MaxHeight = 500.0f;
        float m_HeightOffset = -23.0f;
        float m_LodBaseDistance = 64.0f;
        float m_LodRangeRatio = 2.0f;
        float m_MorphStartRatio = 0.70f;

        bool m_EnableTessellation = true;
        float m_TessellationDistance = 300.0f;
        float m_MaxTessellationLevel = 32.0f;
        float m_TessellationTargetPixels = 12.0f;

        bool m_EnableHeightDetail = true;
        float m_HeightDetailStrength = 0.03f;
        float m_HeightDetailFadeStart = 0.7f;
        float m_AmbientOcclusionFloor = 0.0f;
        Vans::VansTerrainWetSurfaceSettings m_WetSurface;
        Vans::VansTerrainPuddleSettings m_Puddle;

        // A 33x33 regular grid is the conventional CDLOD patch topology. The
        // finest patch remains 16 world units wide, giving 0.5-unit vertices
        // before the optional near-field tessellation stage.
        static constexpr int PatchGridResolution = 32;
        static constexpr float MinPatchWorldSize = 16.0f;
    };
}
