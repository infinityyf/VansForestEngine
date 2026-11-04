#ifndef VANS_TRANSPARENCY_MEASUREMENT_GLSL
#define VANS_TRANSPARENCY_MEASUREMENT_GLSL
#include "TransparencyRecordLayout.h"

layout(std430, set=VANS_TRANSPARENCY_SET, binding=VANS_TRANSPARENCY_BINDING_MEASUREMENT) buffer TransparencyMeasurement
{
    uint transparencyMeasurement[];
};

void TransparencyMeasureRecords(uvec2 pixel, VansTransparencyCaptureParamsGPU frame, uint depthKey, bool radianceQuery)
{
    if (pixel.x >= frame.width || pixel.y >= frame.height) return;
    const uint tileSize = VANS_TRANSPARENCY_TILE_SIZE;
    uvec2 tileCoordinate = pixel / tileSize;
    uvec2 localPixel = pixel % tileSize;
    uint tile = tileCoordinate.y * frame.tileColumns + tileCoordinate.x;
    uint pixelIndex = tile * tileSize * tileSize + localPixel.y * tileSize + localPixel.x;
    uint previous = atomicAdd(transparencyMeasurement[frame.protectedCountOffset + pixelIndex], 1u);
    // Zero denotes an empty tile. The closest depth has the greatest priority.
    atomicMax(transparencyMeasurement[frame.activeTileListOffset + tile], 0x3f800001u - depthKey);
    if (previous == 0xffffffffu)
        atomicOr(transparencyMeasurement[frame.metadataStatsOffset + VANS_TRANSPARENCY_STAT_ALLOCATION_ERRORS], 1u);
    if (radianceQuery && atomicAdd(transparencyMeasurement[frame.queryPayloadOffsetWords + tile], 1u) == 0xffffffffu)
        atomicOr(transparencyMeasurement[frame.metadataStatsOffset + VANS_TRANSPARENCY_STAT_ALLOCATION_ERRORS], 1u);
}

#endif
