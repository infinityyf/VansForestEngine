#pragma once

#include <cstdint>

namespace VansGraphics
{
using VansTextureStreamHandle = std::uint64_t;

struct VansTextureStreamDemand
{
    VansTextureStreamHandle texture;
    std::uint32_t dimension;
};

struct VansRenderBounds;
struct VansRenderViewSnapshot;
class VansRenderClipFrustum;

// Screen coverage is measured against the current internal render viewport.
// Missing or near-plane clipped bounds use a conservative full-screen estimate.
std::uint32_t EstimateTextureStreamDimension(const VansRenderBounds& bounds,
    const VansRenderViewSnapshot& view, const VansRenderClipFrustum& frustum, float uvSpan);
}
