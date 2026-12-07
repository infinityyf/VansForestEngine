#pragma once

#include <cstdint>

namespace VansGraphics
{
using VansTextureStreamHandle = std::uint64_t;

struct VansTextureStreamDemand
{
    VansTextureStreamHandle texture;
    std::uint32_t dimension;
    float importance = 1.0f;
};

struct VansRenderBounds;
struct VansRenderViewSnapshot;
class VansRenderClipFrustum;

// 屏幕占用只用于请求排序，不据此降低可见纹理的完整细节目标。
float TextureStreamImportanceForBounds(const VansRenderBounds& bounds,
    const VansRenderViewSnapshot& view, const VansRenderClipFrustum& frustum);
}
