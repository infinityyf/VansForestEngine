#pragma once

#include "../VulkanCore/VansRenderPass.h"
#include <glm/glm.hpp>
#include <unordered_map>
#include "../../../../EngineAssets/Shaders/PathTracing/PathTracingData.h"
#include "../../../../EngineAssets/Shaders/PathTracing/PathTracingDI.h"

namespace VansGraphics
{
class VansVKCommandBuffer;
class VansGraphicsShader;
class VansComputeShader;
struct VansShaderEntry;
VansShaderEntry MakePathPrimaryShaderEntry();
VansShaderEntry MakePrimaryIntegrator(bool cloth);
VansShaderEntry MakePathGBufferEntry();
VansShaderEntry MakeGBufferIntegrator(bool cloth, bool queue);
enum class PTQueueStage { Resume, Resolve };
VansShaderEntry MakePathQueueStage(PTQueueStage stage, bool cloth);

class VansMesh;
struct VansDrawPacket;
struct VansRenderOpaqueDrawInput;
struct GlobalStateData;

// PT can consume the material attachment in the same submission as the main GBuffer.
class VansPathGBuffer final
{
public:
    enum : unsigned { Reuse=1, Continue=4 };
    static constexpr unsigned HeaderBytes = PT_QUEUE_HEADER_BYTES;
    static constexpr std::uint64_t QueueBytes(std::uint64_t pixels)
    {
        return HeaderBytes + pixels*PT_QUEUE_PACKET_BYTES +
            sizeof(std::uint32_t)*(PT_QUEUE_INDEX_COUNT(pixels) + PT_QUEUE_GROUPS(pixels));
    }
    unsigned mode = 0;
    struct Entry { const VansMesh* mesh; unsigned instance; int material; unsigned indices; };
    std::unordered_multimap<int,Entry> draws;
    std::unique_ptr<VansGraphicsShader> shader;
    VansGraphicsShader* standard = nullptr;
    VansVKBuffer queue;
    std::unique_ptr<VansComputeShader> resume, resolve;
    void Prepare(VkDevice& device, GlobalStateData state, const VansRenderOpaqueDrawInput& input,
        const VansGraphicsShader* source, VansDrawPacket& packet);
    void Reset(VansVKCommandBuffer& command);
};

// Private first-hit visibility at trace resolution. Never writes the deferred GBuffer.
class VansPathPrimary
{
public:
    static constexpr unsigned BytesPerPixel = 20;
    void Append(unsigned indices, glm::vec3 center, glm::vec3 radius);
    bool Create(VkDevice& device, VkExtent2D extent, unsigned terrainTiles);
    bool Record(VansVKCommandBuffer& command, VkDescriptorSetLayout layout, VkDescriptorSet set,
        const glm::mat4& vp, glm::vec4 eye, glm::vec2 jitter, const PTInstanceGPU* objects);
    void Destroy(VkDevice& device);
    VansVKImage visibility, depth;
    VansVKBuffer layers;
private:
    struct Batch { unsigned indices; glm::vec3 center, radius; };
    std::vector<Batch> batches;
    unsigned instances = 0, tiles = 0;
    VkExtent2D size{};
    VansVKRenderPass pass;
    VansFrameBuffer target;
    std::unique_ptr<VansGraphicsShader> shader;
};
}
