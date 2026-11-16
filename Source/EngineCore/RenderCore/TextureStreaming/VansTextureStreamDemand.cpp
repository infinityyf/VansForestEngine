#include "VansTextureStreamDemand.h"

#include "../VansRenderBounds.h"
#include "../VansRenderFrame.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace VansGraphics
{
std::uint32_t EstimateTextureStreamDimension(const VansRenderBounds& bounds,
    const VansRenderViewSnapshot& view, const VansRenderClipFrustum& frustum, float uvSpan)
{
    if (bounds.IsValid() && !frustum.Intersects(bounds))
        return 0;

    const glm::vec2 viewport(view.viewportWidth, view.viewportHeight);
    auto pixels = (std::max)(viewport.x, viewport.y);
    VansProjectedBounds projected;
    if (ProjectRenderBoundsToScreen(bounds, view.view, view.projection, viewport, view.nearClip, projected))
    {
        const auto extent = (projected.uvMax - projected.uvMin) * viewport;
        pixels = (std::max)(extent.x, extent.y);
    }

    constexpr double FootprintMargin = 1.25;
    constexpr double MinimumUvSpan = 0.25;
    const double requested = pixels * FootprintMargin / (std::max)(double(uvSpan), MinimumUvSpan);
    return static_cast<std::uint32_t>(std::clamp(std::ceil(requested), 1.0,
        double((std::numeric_limits<std::uint32_t>::max)())));
}
}
