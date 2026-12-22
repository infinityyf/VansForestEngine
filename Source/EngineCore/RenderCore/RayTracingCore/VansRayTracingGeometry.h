#pragma once

#include "../VulkanCore/VansVKBuffer.h"
#include "../VulkanCore/VansVKBindlessTextureTable.h"
#include "../VansRenderRuntimeConfig.h"
#include "../GICore/VansGIInstanceMaterial.h"
#include "../../../../EngineAssets/Shaders/GI/GIEmissivePolicy.h"
#include <glm/glm.hpp>
#include <array>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace VansGraphics
{
class VansVKDevice;
class VansRenderNode;
class VansMaterial;
class VansPBRMaterial;
class VansMesh;

inline constexpr std::uint32_t MaxClothRayTextureBindings = 2048;
using VansRayTracingMaterialOverrides = std::unordered_map<const VansRenderNode*, VansMaterial*>;
using VansRayTracingTextureRange = std::array<VansMaterialTextureBinding, 5>;
VansRayTracingTextureRange ResolvePbrRayTextureBindings(const VansPBRMaterial& material);

struct VansRayTracingMaterialBindings
{
    std::vector<GIInstanceMaterialGPU> instances;
    std::vector<VansMaterialTextureBinding> textures;
    bool requiresTopLevelRebuild = false;
    bool coverageChanged = false;
};

struct VansRayTracingGeometryEdits
{
    std::unordered_map<const VansRenderNode*,bool> clothExclusions;
    std::unordered_set<const VansRenderNode*> removedNodes;
    VansRayTracingMaterialOverrides materialOverrides;
};

// One owned AS topology and its borrowed asset views. A replacement is built
// independently and published together with the GI descriptors that consume it.
class VansRayTracingGeometry final
{
public:
    explicit VansRayTracingGeometry(VansVKDevice* device=nullptr):m_Device(device) {}
    ~VansRayTracingGeometry();
    VansRayTracingGeometry(const VansRayTracingGeometry&)=delete;
    VansRayTracingGeometry& operator=(const VansRayTracingGeometry&)=delete;

    struct Slot
    {
        VkAccelerationStructureKHR top=VK_NULL_HANDLE;
        VansVKBuffer storage,instances,scratch;
        std::vector<VkAccelerationStructureInstanceKHR> instanceData;
    };
    std::array<Slot,VansCommandRecordingConfig::MaximumFramesInFlight> slots;
    // Mesh allocations stay owned by the scene for this topology's lifetime.
    std::vector<VkDescriptorBufferInfo> vertexBindings;
    std::vector<VkDescriptorBufferInfo> indexBindings;
    std::unordered_map<const VansRenderNode*,std::uint32_t> meshIndices;
    std::vector<std::uint32_t> instanceGeometry;
    std::vector<const VansRenderNode*> instanceNodes;
    std::vector<GIInstanceMaterialGPU> materials;
    std::vector<glm::vec4> emission;
    // Instance scales remain indexed by TLAS instance. Compact projected areas follow them on upload.
    std::vector<glm::vec4> emitterTable;
    std::array<float, GI_EMITTER_LIMIT> emitterPowers{};
    std::array<uint32_t, GI_EMITTER_LIMIT> emitterInstances{};
    void CollectEmitter(const VansMesh& mesh, const glm::mat4& transform, uint32_t instance);
    std::vector<glm::vec4> PackEmission() const;
    std::vector<VansMaterialTextureBinding> textureBindings;
    VansRayTracingMaterialBindings ProjectMaterialOverrides(const VansRayTracingMaterialOverrides& overrides) const;

    int MeshIndex(const VansRenderNode* node) const
    {const auto found=meshIndices.find(node);return found==meshIndices.end()?-1:int(found->second);}
    void RecordTopLevelBuild(VansVKCommandBuffer& command,std::uint32_t slot,bool update);

private:
    VansVKDevice* m_Device;
};
}
