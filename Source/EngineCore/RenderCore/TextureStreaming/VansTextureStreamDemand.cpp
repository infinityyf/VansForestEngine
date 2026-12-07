#include "VansTextureStreamDemand.h"

#include "../VansRenderBounds.h"
#include "../VansRenderFrame.h"

#include <algorithm>

namespace VansGraphics
{
float TextureStreamImportanceForBounds(const VansRenderBounds& bounds,
    const VansRenderViewSnapshot& view, const VansRenderClipFrustum& frustum)
{
    if (bounds.IsValid() && !frustum.Intersects(bounds))
        return 0;

    const glm::vec2 viewport(view.viewportWidth, view.viewportHeight);
    VansProjectedBounds projected;
    if (ProjectRenderBoundsToScreen(bounds, view.view, view.projection, viewport, view.nearClip, projected))
    {
        const auto extent = (projected.uvMax - projected.uvMin) * viewport;
        return (std::max)(1.0f, (std::max)(extent.x, extent.y));
    }
    return (std::max)(viewport.x, viewport.y);
}
}
