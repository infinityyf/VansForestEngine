#include "VansTextureStreamDemand.h"

#include "../VansRenderBounds.h"
#include "../VansRenderFrame.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace VansGraphics
{
glm::vec2 TextureUnitsPerUV(const std::vector<glm::vec3>& positions,
    const std::vector<float>& uv, const std::vector<int>& indices)
{
    if (uv.size() != positions.size() * 2 || indices.size() % 3 != 0) return glm::vec2(0.0f);
    glm::vec2 largestSquared(0.0f);
    for (std::size_t i = 0; i < indices.size(); i += 3)
    {
        const std::size_t a = indices[i], b = indices[i+1], c = indices[i+2];
        if ((std::max)({a,b,c}) >= positions.size()) return glm::vec2(0.0f);
        const auto edge1 = positions[b] - positions[a], edge2 = positions[c] - positions[a];
        const float du1 = uv[2*b] - uv[2*a], dv1 = uv[2*b+1] - uv[2*a+1];
        const float du2 = uv[2*c] - uv[2*a], dv2 = uv[2*c+1] - uv[2*a+1];
        const float det = du1 * dv2 - du2 * dv1;
        if (det == 0.0f) continue;
        // 保守保留最需要精度的 UV 岛。镜像 UV 不改变长度。
        const auto dpdu = (dv2 * edge1 - dv1 * edge2) / det;
        const auto dpdv = (du1 * edge2 - du2 * edge1) / det;
        const glm::vec2 squared(glm::dot(dpdu, dpdu), glm::dot(dpdv, dpdv));
        if (!std::isfinite(squared.x) || !std::isfinite(squared.y)) return glm::vec2(0.0f);
        largestSquared = glm::max(largestSquared, squared);
    }
    return glm::sqrt(largestSquared);
}

std::uint32_t VansTextureStreamDemand::LongEdge(std::uint32_t width, std::uint32_t height) const
{
    if (!vertical) return dimension;
    // Before the first header only the tail can be uploaded. A full-size
    // placeholder demand would be held for the entire downshift grace period.
    if (!width || !height) return (std::max)(dimension, vertical);
    const auto edge = (std::max)(width, height);
    const auto scale = [edge](std::uint32_t pixels, std::uint32_t axis)
    {
        return (std::uint64_t(pixels) * edge + axis - 1) / axis;
    };
    const auto needed = (std::max)(scale(dimension, width), scale(vertical, height));
    return static_cast<std::uint32_t>((std::min<std::uint64_t>)(needed, UINT32_MAX));
}

VansTextureStreamDemand ProjectTextureDemand(const VansRenderBounds& bounds,
    const VansRenderViewSnapshot& view, const VansRenderClipFrustum& frustum,
    glm::vec2 localUnitsPerUV, float maxScale)
{
    if (bounds.IsValid() && !frustum.Intersects(bounds)) return {};
    const glm::vec2 viewport(view.viewportWidth, view.viewportHeight);
    VansTextureStreamDemand result{0, UINT32_MAX, (std::max)(viewport.x, viewport.y)};
    VansProjectedBounds projected;
    if (!ProjectRenderBoundsToScreen(bounds, view.view, view.projection, viewport, view.nearClip, projected))
        return result;
    const auto extent = (projected.uvMax - projected.uvMin) * viewport;
    result.importance = (std::max)({1.0f, extent.x, extent.y});
    // 近裁面相交、未知 UV 或无效变换仍请求完整细节。优先级与每轴需求独立。
    const float w = view.projection[3][3] - view.projection[2][3] * projected.nearestLinearDepth;
    if (!(w > 0.0f)) return result;
    const float focal = 0.5f * (std::max)(std::abs(view.projection[0][0]) * viewport.x,
        std::abs(view.projection[1][1]) * viewport.y);
    const glm::vec2 pixels = localUnitsPerUV * (maxScale * focal / w);
    if (!(pixels.x > 0 && pixels.y > 0 && pixels.x < float(UINT32_MAX) && pixels.y < float(UINT32_MAX)))
        return result;
    result.dimension = static_cast<std::uint32_t>(std::ceil(pixels.x));
    result.vertical = static_cast<std::uint32_t>(std::ceil(pixels.y));
    return result;
}
}
