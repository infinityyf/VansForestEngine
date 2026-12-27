#pragma once

#include <cstdint>
#include <vector>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

namespace VansGraphics
{
using VansTextureStreamHandle = std::uint64_t;

struct VansTextureStreamDemand
{
    VansTextureStreamHandle texture;
    std::uint32_t dimension;
    float importance = 1.0f;
    // 为零时 dimension 表示长边；否则两者分别表示 U、V 所需的纹素数。
    std::uint32_t vertical = 0;
    std::uint32_t detailLimit = 0; // Long edge, applied after UV aspect correction.

    std::uint32_t LongEdge(std::uint32_t width, std::uint32_t height) const;
};

struct VansRenderBounds;
struct VansRenderViewSnapshot;
class VansRenderClipFrustum;

// 每个网格仅在 CPU 几何可用时计算一次，零表示缺失或退化的 UV。
glm::vec2 TextureUnitsPerUV(const std::vector<glm::vec3>& positions,
    const std::vector<float>& uv, const std::vector<int>& indices);

VansTextureStreamDemand ProjectTextureDemand(const VansRenderBounds& bounds,
    const VansRenderViewSnapshot& view, const VansRenderClipFrustum& frustum,
    glm::vec2 localUnitsPerUV, float maxScale);
}
