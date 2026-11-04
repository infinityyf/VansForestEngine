#pragma once

#include "../VulkanCore/VansVKBuffer.h"
#include "../VulkanCore/VansVKImage.h"
#include "../VansRenderRuntimeConfig.h"
#include "../GICore/VansGIInstanceMaterial.h"
#include <glm/glm.hpp>
#include <array>
#include <map>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace VansGraphics
{
class VansVKDevice;
class VansRenderNode;

struct VansRayTracingGeometryEdits
{
    std::unordered_map<const VansRenderNode*,bool> clothExclusions;
    std::unordered_set<const VansRenderNode*> removedNodes;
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
    std::array<std::vector<VansVKBuffer>,VansCommandRecordingConfig::MaximumFramesInFlight> vertices;
    std::vector<VansVKBuffer> indices;
    std::unordered_map<const VansRenderNode*,std::uint32_t> meshIndices;
    std::vector<std::uint32_t> instanceGeometry;
    std::vector<GIInstanceMaterialGPU> materials;
    std::vector<glm::vec4> emission;
    std::vector<VansVKImage> textures;
    std::map<std::string,int> materialTextureIndices;

    int MeshIndex(const VansRenderNode* node) const
    {const auto found=meshIndices.find(node);return found==meshIndices.end()?-1:int(found->second);}
    void RecordTopLevelBuild(VansVKCommandBuffer& command,std::uint32_t slot,bool update);

private:
    VansVKDevice* m_Device;
};
}
