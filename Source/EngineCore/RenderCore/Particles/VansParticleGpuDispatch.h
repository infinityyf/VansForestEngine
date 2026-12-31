#pragma once
#include "../VulkanCore/VansVKBuffer.h"
#include <memory>
#include <glm/glm.hpp>
#include <vector>
namespace VansGraphics
{
class VansVKDevice;
class VansVKCommandBuffer;
struct VansRenderParticleFrameData;
struct VansParticleOutputRange;
struct VansParticleDrawItem;
struct VansParticleRenderDiagnostics;

class VansParticleGpuDispatch final
{
public:
    VansParticleGpuDispatch();
    ~VansParticleGpuDispatch();
    void Shutdown();
    bool Prepare(VansVKDevice& device,uint32_t slot,bool useCompute,
        const glm::mat4& view,const std::vector<VansRenderParticleFrameData>& frames,VansParticleRenderDiagnostics& stats,
        bool capture=false,bool resetHistory=false);
    void ResolveRecordedFrame(bool accepted);
    std::uint64_t MotionResourceBytesPerSlot() const;
    bool Locate(const VansParticleOutputRange& range,VansParticleDrawItem& item) const;
    void Record(VansVKCommandBuffer& command,uint32_t slot);
private:
    struct State;
    std::unique_ptr<State> m_State;
};
}
