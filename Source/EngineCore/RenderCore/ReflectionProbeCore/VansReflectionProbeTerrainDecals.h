#pragma once

#include "../VulkanCore/VansVKBuffer.h"

#include <vector>

namespace VansGraphics
{
    class VansScene;
    class VansVKDevice;

    // Owner of the projected terrain decal inputs for one explicit bake transaction.
    class VansReflectionProbeTerrainDecals final
    {
    public:
        explicit VansReflectionProbeTerrainDecals(VansVKDevice& device) : m_Device(device) {}
        ~VansReflectionProbeTerrainDecals();
        VansReflectionProbeTerrainDecals(const VansReflectionProbeTerrainDecals&) = delete;
        VansReflectionProbeTerrainDecals& operator=(const VansReflectionProbeTerrainDecals&) = delete;

        bool Initialize(const VansScene& scene, float terrainSize, bool includeProjected);
        VkDescriptorSetLayout Layout() const { return m_Layout; }
        VkDescriptorSet Set(bool includeProjected) const { return m_Sets[includeProjected && m_Sets.size() > 1 ? 1 : 0]; }

    private:
        VansVKDevice& m_Device;
        VansVKBuffer m_Triangles;
        VansVKBuffer m_EmptyGrid;
        VansVKBuffer m_Grid;
        VkDescriptorSetLayout m_Layout = VK_NULL_HANDLE;
        std::vector<VkDescriptorSet> m_Sets;
    };
}
