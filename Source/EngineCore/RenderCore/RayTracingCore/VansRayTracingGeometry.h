#pragma once

#include "../VulkanCore/VansVKBuffer.h"
#include "VansRayTracingInstances.h"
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
struct VansLitInputs;
class VansMesh;

// BLAS 对应的实际顶点/索引 ABI，由几何 owner 发布，所有射线消费者共用。
struct alignas(16) VansRayTracingMeshLayout
{
    glm::uvec4 offsets{0u, ~0u, ~0u, ~0u};
    glm::uvec4 formats{0u};
};
static_assert(sizeof(VansRayTracingMeshLayout) == 32);
VansRayTracingMeshLayout DescribeRayTracingMesh(const VansMesh& mesh);

inline constexpr std::uint32_t MaxClothRayTextureBindings = 2048;
using VansRayTracingMaterialOverrides = std::unordered_map<const VansRenderNode*, VansMaterial*>;
using VansRayTracingTextureRange = std::array<VansMaterialTextureBinding, 5>;
VansRayTracingTextureRange ResolvePbrRayTextureBindings(const VansLitInputs& material);

struct VansRayTracingMaterialBindings
{
    std::vector<GIInstanceMaterialGPU> instances;
    std::vector<VansMaterialTextureBinding> textures;
    bool requiresTopLevelRebuild = false;
};

struct VansRayTracingGeometryEdits
{
    std::unordered_map<const VansRenderNode*,bool> clothExclusions;
    std::unordered_set<const VansRenderNode*> removedNodes;
    VansRayTracingMaterialOverrides materialOverrides;
};

// One frame slot, owned independently by each ray-visible instance set.
struct VansRayTracingTopLevel final
{
    VansRayTracingTopLevel() = default;
    ~VansRayTracingTopLevel();
    VansRayTracingTopLevel(const VansRayTracingTopLevel&) = delete;
    VansRayTracingTopLevel& operator=(const VansRayTracingTopLevel&) = delete;
    VkAccelerationStructureKHR top = VK_NULL_HANDLE;
    VansVKBuffer storage, instances, scratch;
    VansRayTracingInstances instanceData;
    void Record(VansVKDevice& device, VansVKCommandBuffer& command, std::uint32_t slot, bool update = false);
    static VkTransformMatrixKHR Transform(const glm::mat4& transform);
private:
    VkDeviceSize m_RequiredScratch = 0;
    VansVKDevice* m_Device = nullptr;
};

// 材质倍率和投影灯可以独立于加速结构更新。
struct VansRayTracingEmission
{
    std::vector<glm::vec4> emission;
    // Instance scales remain indexed by TLAS instance. Compact projected areas follow them on upload.
    std::vector<glm::vec4> emitterTable;
    std::array<float, GI_EMITTER_LIMIT> emitterPowers{};
    std::array<uint32_t, GI_EMITTER_LIMIT> emitterInstances{};
    void CollectEmitter(const VansMesh& mesh, const glm::mat4& transform, uint32_t instance);
    std::vector<glm::vec4> PackEmission() const;
};

// One owned AS topology and its borrowed asset views. A replacement is built
// independently and published together with the GI descriptors that consume it.
class VansRayTracingGeometry final
{
public:
    std::array<VansRayTracingTopLevel, VansCommandRecordingConfig::MaximumFramesInFlight> slots;
    // Mesh allocations stay owned by the scene for this topology's lifetime.
    std::vector<VkDescriptorBufferInfo> vertexBindings;
    std::vector<VkDescriptorBufferInfo> indexBindings;
    std::vector<VansRayTracingMeshLayout> meshLayouts;
    std::unordered_map<const VansRenderNode*,std::uint32_t> meshIndices;
    std::vector<std::uint32_t> instanceGeometry;
    std::vector<const VansRenderNode*> instanceNodes;
    std::vector<GIInstanceMaterialGPU> materials;
    std::vector<uint32_t> emissiveInstances;
    VansRayTracingEmission lighting;
    std::vector<VansMaterialTextureBinding> textureBindings;
    VansRayTracingMaterialBindings ProjectMaterialOverrides(const VansRayTracingMaterialOverrides& overrides) const;

    int MeshIndex(const VansRenderNode* node) const
    {const auto found=meshIndices.find(node);return found==meshIndices.end()?-1:int(found->second);}
};
}
