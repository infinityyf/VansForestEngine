#pragma once

#include "../GeometryCore/VansRenderBoundsIndex.h"
#include "../VegetationCore/VansVegetationSystem.h"
#include "../VulkanCore/VansMesh.h"

#include <unordered_map>

namespace Vans
{
    struct VansPlantVariant;
}

namespace VansGraphics
{
    class VansGrassMaterial;
    class VansScene;
    class VansVegetationCollection;

    // Reuses one set of pose buffers across the synchronous faces of an Editor bake.
    class VansReflectionProbeGrassCapture final
    {
    public:
        VansReflectionProbeGrassCapture(VansVKDevice& device, const VansVegetationCollection* vegetation);
        ~VansReflectionProbeGrassCapture();
        VansReflectionProbeGrassCapture(const VansReflectionProbeGrassCapture&) = delete;
        VansReflectionProbeGrassCapture& operator=(const VansReflectionProbeGrassCapture&) = delete;

        bool PrepareFace(VansScene& scene, const glm::mat4& worldToClip, const glm::vec3& capturePosition);
        bool Record(VansVKCommandBuffer& command, GlobalStateData state, VansGraphicsShader& shader,
            std::vector<VkDescriptorSetLayout> layouts, std::vector<VkDescriptorSet> sets);

    private:
        struct Geometry
        {
            std::unique_ptr<VansMesh> blade;
            std::vector<GrassRenderConfig> parts;
            uint32_t highestLod = 0;
        };

        struct Draw
        {
            const Geometry* geometry;
            uint32_t lod, firstInstance, instanceCount, blades, bones;
        };

        bool PrepareMaterials(const Geometry& geometry);
        bool Upload(VansVKBuffer& buffer, const void* data, VkDeviceSize bytes, VkDeviceSize limit);
        VansVKDevice& m_Device;
        const VansVegetationCollection* m_Vegetation;
        VansRenderBoundsIndex m_Bounds;
        VkDeviceSize m_BufferLimit = 0;
        std::unordered_map<const Vans::VansPlantVariant*, Geometry> m_Geometry;
        std::unordered_map<const VansGrassMaterial*, VkDescriptorSet> m_MaterialSets;
        std::vector<Draw> m_Draws;
        VansVKBuffer m_Instances, m_Poses, m_Scatter;
        VkDescriptorSetLayout m_DrawLayout = VK_NULL_HANDLE;
        VkDescriptorSetLayout m_MaterialLayout = VK_NULL_HANDLE;
        VkDescriptorSet m_DrawSet = VK_NULL_HANDLE;
    };
}
