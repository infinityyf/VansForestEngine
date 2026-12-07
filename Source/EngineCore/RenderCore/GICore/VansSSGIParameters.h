#pragma once

#include "VansGISettings.h"
#include "../../../../EngineAssets/Shaders/SSGI/SSGIClipmapLayout.h"
#include <array>

namespace VansGraphics
{
    struct alignas(16) VansSSGIRegionParameters
    {
        // w 为 std140 对齐保留位；图集尺寸由 Shader 查询物理纹理。
        glm::vec4 volumeMin;
        glm::vec4 volumeSizeAndBias;
        // xyz 为追踪距离、淡出起点和区域淡出距离，w 为对齐保留位。
        glm::vec4 traceParams;
        glm::vec4 gridDimensionsAndPriority;
    };
    static_assert(sizeof(VansSSGIRegionParameters) == 64, "SSGI region parameter layout must match GLSL");

    struct alignas(16) VansSSGIParameters
    {
        static constexpr uint32_t ProbeCacheTileSize = SSGI_CLIPMAP_TILE_SIZE;
        static constexpr float ScreenTraceFadeStartRatio = 0.75f;

        glm::vec4 screenSize;
        // x 区域数，y 已解析的屏幕追踪距离，z 淡出起始比例，w 稀疏布局标志。
        glm::vec4 regionInfo;
        std::array<VansSSGIRegionParameters, kGIMaximumRegionCount> regions{};
        // x 为 Deferred 直接显示探针辐照度，y 为诊断曝光。
        glm::vec4 deferredProbeDebug;
        glm::vec4 directionalReconstruction; // x：无屏幕锚点时直接读取 E/π；其余为 std140 保留位。
    };
    static_assert(sizeof(VansSSGIParameters) == 64 + 64 * kGIMaximumRegionCount, "SSGI parameter layout must match GLSL");

    VansSSGIParameters BuildSSGIParameters(const VansGISettings& gi, uint32_t renderWidth, uint32_t renderHeight);
    // 屏幕查询与历史响应共同消费；世界探针传输距离继续由世界 owner 维护。
    float ResolveSSGIScreenTraceDistance(float transportDistance);

    struct alignas(16) VansSSGIAtrousPushConstants
    {
        uint32_t stepWidth = 1;
        float planeToleranceScale = 1.0f;
        float normalPower = 32.0f;
        float materialWeight = 0.0f;
    };
    static_assert(sizeof(VansSSGIAtrousPushConstants) == 16, "SSGI A-Trous push constant layout must match GLSL");
}
