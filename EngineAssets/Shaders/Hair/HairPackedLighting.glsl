#ifndef VANS_HAIR_PACKED_LIGHTING_GLSL
#define VANS_HAIR_PACKED_LIGHTING_GLSL

#include "HairVisibilityData.glsl"
#include "../Transparency/TransparencyFrame.glsl"
#include "../Transparency/TransparencyMetadata.glsl"
#include "../Transparency/TransparencyPackedLayout.glsl"
#include "../Transparency/TransparencyTransport.glsl"
#include "../Transparency/TransparencyMediaPrefix.glsl"

const uint HAIR_PACKED_LIGHTING_READY = 1u;

bool HairPackedLightingFrame()
{
    return transparencyFrame.mode == VANS_TRANSPARENCY_MODE_HAIR_MEDIA &&
        TransparencyUsesPackedRecords(transparencyFrame) &&
        transparencyFrame.peelCursorOffset == 0u &&
        transparencyFrame.suffixEntryCount != 0u &&
        transparencyFrame.mediaPrefixOffsetWords != 0u;
}

uint HairPackedLightingScratch(uint dense)
{
    // The cloud prefix is complete. Its first cut's six scratch words can
    // hold the accumulation and readiness until the surface-prefix stage.
    return transparencyFrame.mediaPrefixOffsetWords +
        dense * HAIR_LAYER_COUNT * VANS_TRANSPARENCY_MEDIA_QUERY_WORDS + VANS_TRANSPARENCY_MEDIA_PREFIX_WORDS;
}

bool HairPackedLightingReady(uvec2 pixel, VansTransparencyResolveParamsGPU region, out uint scratch)
{
    if (pixel.x < region.x || pixel.y < region.y || pixel.x - region.x >= region.width ||
        pixel.y - region.y >= region.height ||
        pixel.x >= transparencyFrame.width || pixel.y >= transparencyFrame.height)
        return false;
    uint firstDepth = hairLayerDepths[HairPixelBase(ivec2(pixel), transparencyFrame.width)];
    if (firstDepth == VANS_TRANSPARENCY_EMPTY_KEY || firstDepth == 0u ||
        !HairPackedLightingFrame() || TransparencyMediaQueryStatus() != 0u)
        return false;

    const uint tileSize = VANS_TRANSPARENCY_TILE_SIZE;
    uint tile = (pixel.y / tileSize) * transparencyFrame.tileColumns + pixel.x / tileSize;
    uint page = transparencyMetadata[VANS_TRANSPARENCY_METADATA_HEADER_WORDS + tile];
    uint activePages = transparencyMetadata[transparencyFrame.metadataStatsOffset + VANS_TRANSPARENCY_STAT_ACTIVE_PAGES];
    if (page >= activePages || activePages > transparencyFrame.activeTileCapacity)
        return false;
    uint dense = page * (tileSize * tileSize) + (pixel.y % tileSize) * tileSize + pixel.x % tileSize;
    if (dense >= transparencyFrame.frontKeyCapacity / HAIR_LAYER_COUNT)
        return false;
    scratch = HairPackedLightingScratch(dense);
    return transparencyMetadata[scratch + 4u] == HAIR_PACKED_LIGHTING_READY;
}
#endif
