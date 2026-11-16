#ifndef VANS_TRANSPARENCY_RETAINED_GLSL
#define VANS_TRANSPARENCY_RETAINED_GLSL
#include "TransparencyFrame.glsl"
#include "TransparencyCapture.glsl"
#include "TransparencyMediaPrefix.glsl"
#include "TransparencyRetainedTypes.glsl"
TransparencyRetainedRange TransparencyGetRetainedRange(uvec2 pixel)
{
    TransparencyRetainedRange value = TransparencyRetainedRange(0u, 0u, 0u, 0u, TRANSPARENCY_RANGE_EMPTY);
    if (TransparencyMediaQueryStatus()!=0u) { value.status=TRANSPARENCY_RANGE_INVALID; return value; }
    if (pixel.x >= transparencyFrame.width || pixel.y >= transparencyFrame.height) return value;
    if (transparencyMetadata[transparencyFrame.metadataStatsOffset + VANS_TRANSPARENCY_STAT_ALLOCATION_ERRORS] != 0u ||
        transparencyMetadata[transparencyFrame.metadataStatsOffset + VANS_TRANSPARENCY_STAT_CAPTURE_ERRORS] != 0u)
    {
        value.status = TRANSPARENCY_RANGE_INVALID;
        return value;
    }
    uint tile = (pixel.y/VANS_TRANSPARENCY_TILE_SIZE) * transparencyFrame.tileColumns + pixel.x/VANS_TRANSPARENCY_TILE_SIZE;
    uint page = transparencyMetadata[VANS_TRANSPARENCY_METADATA_HEADER_WORDS + tile];
    if (page == VANS_TRANSPARENCY_EMPTY_KEY) return value;
    value.status = TRANSPARENCY_RANGE_REPLAY;
    if (page >= transparencyFrame.activeTileCapacity) return value;
    uint dense = TransparencyDensePixel(pixel, transparencyFrame);
    const bool packed = TransparencyUsesPackedRecords(transparencyFrame);
    if (!packed)
    {
        value.frontStart = dense * VANS_TRANSPARENCY_FRONT_LAYER_COUNT;
        while (value.frontCount < VANS_TRANSPARENCY_FRONT_LAYER_COUNT &&
            transparencyFrontKeys[value.frontStart + value.frontCount].x != VANS_TRANSPARENCY_EMPTY_KEY) ++value.frontCount;
    }
    uint pixels = transparencyFrame.frontKeyCapacity / VANS_TRANSPARENCY_FRONT_LAYER_COUNT;
    uint count = transparencyMetadata[transparencyFrame.protectedCountOffset + dense];
    uint offset = transparencyMetadata[transparencyFrame.protectedCountOffset + pixels + dense];
    if (count > transparencyFrame.protectedRecordCapacity || offset > transparencyFrame.protectedRecordCapacity-count) return value;
    value.status = TRANSPARENCY_RANGE_INVALID;
    if (transparencyMetadata[transparencyFrame.protectedCountOffset + 2u*pixels + dense] != count ||
        (!packed && count != 0u && value.frontCount != VANS_TRANSPARENCY_FRONT_LAYER_COUNT)) return value;
    value.protectedStart = packed ? offset : transparencyFrame.frontKeyCapacity + offset;
    value.protectedCount = count;
    value.status = value.frontCount + count == 0u ? TRANSPARENCY_RANGE_EMPTY : TRANSPARENCY_RANGE_COMPLETE;
    return value;
}
VansTransparencySurfaceRecordGPU TransparencyReadRetainedSurface(TransparencyRetainedRange range, uint layer)
{
    return transparencyRecords[TransparencyRetainedSlot(range,layer)];
}
#endif
