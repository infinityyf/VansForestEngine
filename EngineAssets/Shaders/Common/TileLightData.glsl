#ifndef TILE_LIGHT_DATA_GLSL
#define TILE_LIGHT_DATA_GLSL

// ============================================================================
// TileLightData.glsl — TileLight 屏幕空间分格数据结构
//
// 依赖：调用方须在 include 本文件前先 include CameraData.glsl（提供 ScreenParams）
// 用法（读取 pass）：
//   layout(set=0, binding=9)  readonly buffer TileLightGrid      → tileLightHeaders[]
//   layout(set=0, binding=10) readonly buffer TileLightIndexList → tileLightIndices[]
// ============================================================================

#include "TileLightLayout.h"

bool IsPointShadowFallbackSelected(TileLightHeader header, uint lightIndex)
{
    return lightIndex == header.fallbackPoint0 || lightIndex == header.fallbackPoint1;
}

bool IsSpotShadowFallbackSelected(TileLightHeader header, uint lightIndex)
{
    return lightIndex == header.fallbackSpot;
}

bool IsRectShadowFallbackSelected(TileLightHeader header, uint lightIndex)
{
    return lightIndex == header.fallbackRect;
}

// --- Set 0 只读绑定（BuildTileLightList.comp 写，其余 pass 读）---
layout(set = 0, binding = 9, std430)
readonly buffer TileLightGrid
{
    TileLightHeader tileLightHeaders[];
};

layout(set = 0, binding = 10, std430)
readonly buffer TileLightIndexList
{
    uint tileLightIndices[];
};

// Ascending indices preserve the accumulation order of the original full light loop.
// Only set bits are visited; each mask word is fetched once per iterator.
struct TileLightIterator
{
    uint nextWord;
    uint endWord;
    uint bits;
    uint baseIndex;
    uint nextBase;
    uint lightIndex;
};

TileLightIterator MakeTileLightIterator(uint offset, uint words, uint count)
{
    return TileLightIterator(offset, offset + (count == 0u ? 0u : words), 0u, 0u, 0u, 0u);
}
TileLightIterator GetTilePointLights(TileLightHeader header)
{ return MakeTileLightIterator(header.pointOffset, uint(TILE_LIGHT_POINT_WORDS), header.pointCount); }
TileLightIterator GetTileSpotLights(TileLightHeader header)
{ return MakeTileLightIterator(header.spotOffset, uint(TILE_LIGHT_SPOT_WORDS), header.spotCount); }
TileLightIterator GetTileRectLights(TileLightHeader header)
{ return MakeTileLightIterator(header.rectOffset, uint(TILE_LIGHT_RECT_WORDS), header.rectCount); }

bool AdvanceTileLight(inout TileLightIterator iterator)
{
    while (iterator.bits == 0u)
    {
        if (iterator.nextWord == iterator.endWord) return false;
        iterator.bits = tileLightIndices[iterator.nextWord++];
        iterator.baseIndex = iterator.nextBase;
        iterator.nextBase += 32u;
    }
    iterator.lightIndex = iterator.baseIndex + uint(findLSB(iterator.bits));
    iterator.bits &= iterator.bits - 1u;
    return true;
}

// ---------------------------------------------------------------------------
// GetFragTileLightHeader — 根据当前片元坐标返回对应 tile 的 TileLightHeader
// 仅供 Fragment Shader 调用（依赖 gl_FragCoord 和 ScreenParams）
// 使用方须在 include 本文件前 #define TILE_LIGHT
// ---------------------------------------------------------------------------
#ifdef TILE_LIGHT
TileLightHeader GetFragTileLightHeader()
{
    // gl_FragCoord.xy：Vulkan 坐标系，(0,0) 在左上角，y 向下递增
    uint tileX     = uint(gl_FragCoord.x) / uint(TILE_LIGHT_TILE_SIZE);
    uint tileY     = uint(gl_FragCoord.y) / uint(TILE_LIGHT_TILE_SIZE);
    uint tileGridX = (uint(ScreenParams.x) + uint(TILE_LIGHT_TILE_SIZE) - 1u)
                     / uint(TILE_LIGHT_TILE_SIZE);
    uint tileIdx   = tileY * tileGridX + tileX;
    return tileLightHeaders[tileIdx];
}
#endif // TILE_LIGHT

#endif // TILE_LIGHT_DATA_GLSL
