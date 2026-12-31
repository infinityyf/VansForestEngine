#pragma once
#include "VansParticleInstanceData.h"
#include "VansParticleGpuBatch.h"
#include "VansParticleSortPolicy.h"
#include <vector>
#include <cstdint>

namespace VansGraphics
{
struct VansParticleLightData
{
    glm::vec3 position;
    float radius;
    glm::vec3 color;
    float intensity;
};
struct VansParticleRibbonPoint
{
    glm::vec3 position{0.0f};
    float width = 0.0f;
    glm::vec4 color{1.0f};
    float u = 0.0f;
    uint64_t sequence = 0;
};
struct VansParticleRibbonStrip
{
    uint64_t ribbonId = 0;
    bool hasSourceRoot = false;
    // ParticleCore 已完成断带、根部附着、宽度、颜色和 UV 计算；点按 sequence
    // 严格递减。RenderCore 只能依据当前视图把该不可变点串展开为三角形带。
    std::vector<VansParticleRibbonPoint> points;
};
struct VansParticleOutputRange
{
    uint32_t emitterIndex = 0, outputIndex = 0;
    VansParticleRenderSortMode renderSortMode = VansParticleRenderSortMode::None;
    uint32_t surfaceFirst = 0, surfaceCount = 0;
    uint32_t ribbonFirst = 0, ribbonCount = 0;
    uint32_t axisFirst = 0;
    uint32_t gpuBatch=UINT32_MAX, gpuBatchCount=0;
};
// 连续载荷只存一份，范围将输出绑定到不可变定义中的发射器。
struct VansParticleFrameData
{
    std::vector<VansParticleInstanceData> instances;
    std::vector<std::uint64_t> surfaceIdentities; // Parallel to instances, never pool indices.
    std::vector<VansVolumetricParticleInstanceData> medium;
    std::vector<VansParticleRibbonStrip> ribbons;
    std::vector<VansParticleLightData> lights;
    std::vector<VansParticleOutputRange> outputs;
    // 按需发布。与对应表面顺序一致，不为普通贴片分配。
    std::vector<glm::vec3> axes;
    std::vector<VansParticleGpuBatch> gpuBatches;
    size_t SurfaceCount() const
    {
        size_t n=instances.size();
        for (const auto& batch:gpuBatches) n+=batch.alive;
        return n;
    }
    void ExpandGpuBatches(VansParticleFrameData& dst) const;
};
}
