#ifndef VANS_TRANSPARENCY_CAPTURE_GLSL
#define VANS_TRANSPARENCY_CAPTURE_GLSL

#include "TransparencySelection.glsl"
#include "TransparencyRecords.glsl"
#include "TransparencyPackedLayout.glsl"

layout(std430, set=VANS_TRANSPARENCY_SET, binding=VANS_TRANSPARENCY_BINDING_RECORDS) buffer TransparencySurfaceRecords
{
    VansTransparencySurfaceRecordGPU transparencyRecords[];
};
#include "TransparencyMetadata.glsl"

const uint TRANSPARENCY_CAPTURE_WRITTEN = 1u;
const uint TRANSPARENCY_CAPTURE_DEEPER = 2u;
const uint TRANSPARENCY_CAPTURE_INVALID = 4u;
const uint TRANSPARENCY_CAPTURE_PROTECTED_OVERFLOW = 5u;

void TransparencyMarkPixel(uvec2 pixel, VansTransparencyCaptureParamsGPU frame)
{
    if (pixel.x >= frame.width || pixel.y >= frame.height) return;
    uint tile = (pixel.y / VANS_TRANSPARENCY_TILE_SIZE) * frame.tileColumns + pixel.x / VANS_TRANSPARENCY_TILE_SIZE;
    atomicMin(transparencyMetadata[VANS_TRANSPARENCY_METADATA_HEADER_WORDS + tile], 0u);
}

uint TransparencyDensePixel(uvec2 pixel, VansTransparencyCaptureParamsGPU frame)
{
    if (pixel.x >= frame.width || pixel.y >= frame.height) return VANS_TRANSPARENCY_EMPTY_KEY;
    uint tile = (pixel.y / VANS_TRANSPARENCY_TILE_SIZE) * frame.tileColumns + pixel.x / VANS_TRANSPARENCY_TILE_SIZE;
    uint page = transparencyMetadata[VANS_TRANSPARENCY_METADATA_HEADER_WORDS + tile];
    if (page >= frame.activeTileCapacity) return VANS_TRANSPARENCY_EMPTY_KEY;
    uint activePages = transparencyMetadata[frame.metadataStatsOffset + VANS_TRANSPARENCY_STAT_ACTIVE_PAGES];
    if (activePages > frame.activeTileCapacity || page >= activePages)
    {
        atomicOr(transparencyMetadata[frame.metadataStatsOffset + VANS_TRANSPARENCY_STAT_ALLOCATION_ERRORS], 1u);
        return VANS_TRANSPARENCY_EMPTY_KEY;
    }
    return page * (VANS_TRANSPARENCY_TILE_SIZE * VANS_TRANSPARENCY_TILE_SIZE) +
        (pixel.y % VANS_TRANSPARENCY_TILE_SIZE) * VANS_TRANSPARENCY_TILE_SIZE + pixel.x % VANS_TRANSPARENCY_TILE_SIZE;
}

void TransparencyCountRecords(uint densePixel, VansTransparencyCaptureParamsGPU frame)
{
    uint previous = atomicAdd(transparencyMetadata[frame.protectedCountOffset + densePixel], 1u);
    if (previous == 0xffffffffu)
        atomicOr(transparencyMetadata[frame.metadataStatsOffset + VANS_TRANSPARENCY_STAT_ALLOCATION_ERRORS], 1u);
}

// The caller has validated densePixel against the same immutable page table.
uint TransparencyCaptureSurface(uvec2 key, uint densePixel, VansTransparencyCaptureParamsGPU frame,
    uint kindAndFlags, uint payloadIndex, TransparencyTransport surface, float coverage, float blendAlpha,
    vec2 motion, float rayDistanceMeters, uint motionValidityAndPolicy, out uint recordSlot)
{
    recordSlot = VANS_TRANSPARENCY_EMPTY_KEY;
    // Count/scan 错误在 Capture 中只读；写槽和 payload 均由当前唯一片元拥有。
    if (transparencyMetadata[frame.metadataStatsOffset + VANS_TRANSPARENCY_STAT_ALLOCATION_ERRORS] != 0u)
        return TRANSPARENCY_CAPTURE_INVALID;
    uint slot;
    bool protectedRecord = false;
    if (TransparencyUsesPackedRecords(frame))
    {
        const uint pixels = frame.frontKeyCapacity / VANS_TRANSPARENCY_FRONT_LAYER_COUNT;
        const uint count = transparencyMetadata[frame.protectedCountOffset + densePixel];
        const uint offset = transparencyMetadata[frame.protectedCountOffset + pixels + densePixel];
        const uint remaining = atomicAdd(transparencyMetadata[frame.protectedCountOffset + 2u * pixels + densePixel], 0xffffffffu);
        if (remaining == 0u || remaining > count ||
            count > frame.protectedRecordCapacity || offset > frame.protectedRecordCapacity - count)
        {
            atomicOr(transparencyMetadata[frame.metadataStatsOffset + VANS_TRANSPARENCY_STAT_CAPTURE_ERRORS], 1u);
            return TRANSPARENCY_CAPTURE_INVALID;
        }
        slot = offset + remaining - 1u;
        protectedRecord = true;
    }
    else if (frame.peelCursorOffset != 0u)
    {
        uint rank = TransparencySelectedLayer(key, densePixel);
        if (rank == VANS_TRANSPARENCY_EMPTY_KEY) return TRANSPARENCY_CAPTURE_DEEPER;
        slot = densePixel * VANS_TRANSPARENCY_FRONT_LAYER_COUNT + rank;
    }
    else
    {
        uint pixels = frame.frontKeyCapacity / VANS_TRANSPARENCY_FRONT_LAYER_COUNT;
        uint count = transparencyMetadata[frame.protectedCountOffset + densePixel];
        uint offset = transparencyMetadata[frame.protectedCountOffset + pixels + densePixel];
        uint remaining = atomicAdd(transparencyMetadata[frame.protectedCountOffset + 2u*pixels + densePixel], 0xffffffffu);
        if (remaining == 0u || (remaining > VANS_TRANSPARENCY_FRONT_LAYER_COUNT &&
            remaining - VANS_TRANSPARENCY_FRONT_LAYER_COUNT - 1u >= count))
        {
            atomicOr(transparencyMetadata[frame.metadataStatsOffset + VANS_TRANSPARENCY_STAT_CAPTURE_ERRORS], 1u);
            return TRANSPARENCY_CAPTURE_INVALID;
        }
        if (count > frame.protectedRecordCapacity || offset > frame.protectedRecordCapacity-count)
        {
            // 容量不足的整个像素拒绝写入，避免发布一份不完整的 Front 子集。
            if (remaining > VANS_TRANSPARENCY_FRONT_LAYER_COUNT &&
                remaining - VANS_TRANSPARENCY_FRONT_LAYER_COUNT == count)
                atomicAdd(transparencyMetadata[frame.metadataStatsOffset + VANS_TRANSPARENCY_STAT_PROTECTED_OVERFLOW_PIXELS], 1u);
            return TRANSPARENCY_CAPTURE_PROTECTED_OVERFLOW;
        }
        protectedRecord = remaining > VANS_TRANSPARENCY_FRONT_LAYER_COUNT;
        slot = protectedRecord ? frame.frontKeyCapacity + offset + remaining - VANS_TRANSPARENCY_FRONT_LAYER_COUNT - 1u :
            densePixel * VANS_TRANSPARENCY_FRONT_LAYER_COUNT + remaining - 1u;
    }
    VansTransparencySurfaceRecordGPU record;
    uint payload = (kindAndFlags & VANS_TRANSPARENCY_FLAG_RADIANCE_QUERY) != 0u ? slot : payloadIndex;
    uvec2 surfaceKey = frame.peelCursorOffset != 0u ? TransparencyReverseKey(key) : key;
    if (!TransparencyPackSurface(surfaceKey, kindAndFlags, payload, surface, coverage, blendAlpha, motion,
        rayDistanceMeters, motionValidityAndPolicy, record))
    {
        atomicOr(transparencyMetadata[frame.metadataStatsOffset + VANS_TRANSPARENCY_STAT_CAPTURE_ERRORS], 1u);
        return TRANSPARENCY_CAPTURE_INVALID;
    }
    if (frame.peelCursorOffset == 0u) transparencyFrontKeys[slot] = key;
    transparencyRecords[slot] = record;
    recordSlot = slot;
    atomicAdd(transparencyMetadata[frame.metadataStatsOffset + VANS_TRANSPARENCY_STAT_CAPTURE_WRITES], 1u);
    if (protectedRecord) atomicAdd(transparencyMetadata[frame.metadataStatsOffset + VANS_TRANSPARENCY_STAT_PROTECTED_STORED], 1u);
    return TRANSPARENCY_CAPTURE_WRITTEN;
}
#endif
