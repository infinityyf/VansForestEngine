#pragma once
#include <memory>
#include <cstdint>
#include <vulkan/vulkan.h>

namespace VansGraphics
{
class VansVKCommandBuffer;
class VansVKDevice;
class VansScene;
struct VansSparseVolumeQuality;
struct VansVolumeDiagnostics;

// Private intermediate images of the graphics queue's Scene Media Background pass.
class VansVolumeScreen final
{
public:
    VansVolumeScreen();
    ~VansVolumeScreen();
    void Prepare(VansVKDevice& device,uint32_t slot,const VansSparseVolumeQuality& quality,
        bool direct,bool continuous,float voxelFootprint,VansVolumeDiagnostics& stats);
    bool Record(VansVKCommandBuffer& command,const VansScene& scene,uint32_t slot,
        VkDescriptorSetLayout layout,VkDescriptorSet background);
    void Resolve(bool submitted);
private:
    struct State;
    std::unique_ptr<State> m_State;
};
}
