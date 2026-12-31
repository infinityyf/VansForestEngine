#pragma once
#include <memory>
#include <vulkan/vulkan.h>
#include <vector>
#include <cstdint>

namespace Vans { class VansAsyncIO; }
namespace VansGraphics
{
class VansScene;
class VansVKDevice;
class VansVKCommandBuffer;
struct VansMediumCaster;
struct VansRenderStartupResources;

struct VansVolumeDiagnostics
{
    uint64_t readBytes=0,requestedBytes=0,decodeUs=0,waitUs=0,uploadBytes=0;
    uint64_t hostBytes=0,textureBytes=0,stagingBytes=0,lightingBytes=0,tableBytes=0;
    uint32_t reads=0,canceled=0,corrupt=0,throttled=0,fine=0,coarse=0,held=0,missing=0;
    uint64_t screenBytes=0;
    uint32_t screenWidth=0,screenHeight=0;
    bool historyUsed=false;
    uint32_t firstFrame=0,nextFrame=0,distant=0;
    float fraction=0;
};

class VansVolumeRenderer final
{
public:
    VansVolumeRenderer();
    ~VansVolumeRenderer();
    void Prepare(VansVKDevice& device,const VansScene& scene,const VansRenderStartupResources& resources,
        std::shared_ptr<Vans::VansAsyncIO> io,uint32_t slot);
    bool RecordScreen(VansVKCommandBuffer& command,const VansScene& scene,uint32_t slot,
        VkDescriptorSetLayout layout,VkDescriptorSet background);
    void ResolveScreen(bool submitted);
    void RecordUploads(VansVKCommandBuffer& command,uint32_t slot);
    void ResolveUploads(uint32_t slot,bool accepted);
    void RecordLighting(VansVKCommandBuffer& command,const VansScene& scene,uint32_t slot);
    void ReleaseAtIdle();
    const std::vector<VansMediumCaster>& Casters() const;
    VansVolumeDiagnostics Diagnostics() const;
private:
    struct State;
    std::unique_ptr<State> m_State;
};
}
