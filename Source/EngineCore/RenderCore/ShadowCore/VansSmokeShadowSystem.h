#pragma once
#include <memory>
#include <vector>
#include <cstdint>

namespace VansGraphics
{
class VansVKDevice;
class VansVKCommandBuffer;
class VansScene;
struct VansMediumCaster;
struct VansSmokeShadowQuality;
struct VansRenderViewSnapshot;
struct VansRenderSceneFrameSnapshot;
struct VansPunctualShadowGPU;

// 图形队列生成本帧的光学厚度矩，按退役帧槽发布，独立于几何阴影缓存。
class VansSmokeShadowSystem final
{
public:
    VansSmokeShadowSystem();
    ~VansSmokeShadowSystem();
    void Prepare(VansVKDevice& device, const VansSmokeShadowQuality& quality,
        const VansRenderViewSnapshot& camera, const VansRenderSceneFrameSnapshot& scene,
        const std::vector<VansPunctualShadowGPU>& shadows, const VansScene& owner,
        const std::vector<VansMediumCaster>& volumes, uint32_t slot);
    void Record(VansVKCommandBuffer& command, uint32_t slot);
    void DiscardFrame(uint32_t slot);
    void ReleaseAtIdle();
private:
    struct State;
    std::unique_ptr<State> m_State;
};
}
