#ifndef VANS_TRANSPARENCY_PACKED_LAYOUT_GLSL
#define VANS_TRANSPARENCY_PACKED_LAYOUT_GLSL
#include "TransparencyRecordLayout.h"

bool TransparencyUsesPackedRecords(VansTransparencyCaptureParamsGPU frame)
{
    return (frame.rank & VANS_TRANSPARENCY_PACKED_RESOLVE_BIT) != 0u;
}

uint TransparencyResolveStateOffset(VansTransparencyCaptureParamsGPU frame, uint fixedOffset)
{
    return TransparencyUsesPackedRecords(frame) ? frame.rank & ~VANS_TRANSPARENCY_PACKED_RESOLVE_BIT : fixedOffset;
}

struct TransparencyPackedLayout
{
    uint pixels;
    uint resolveOffset;
    uint mediaOffset;
    uint queryOffset;
    uint suffixOffset;
};

bool TransparencyReservePackedWords(inout uint cursor, uint end, uint count, uint stride, out uint offset)
{
    offset = cursor;
    if (cursor > end || count > (end - cursor) / stride) return false;
    cursor += count * stride;
    return true;
}

bool TransparencyPlanPackedLayout(uvec3 demand, VansTransparencyMeasuredWindowParamsGPU window,
    out TransparencyPackedLayout packedLayout)
{
    packedLayout = TransparencyPackedLayout(0u, 0u, 0u, 0u, 0u);
    const uint tilePixels = VANS_TRANSPARENCY_TILE_SIZE * VANS_TRANSPARENCY_TILE_SIZE;
    if (demand.x > window.tileCount || demand.x > 0xffffffffu / (tilePixels * VANS_TRANSPARENCY_FRONT_LAYER_COUNT) ||
        demand.y > window.packedRecordCapacity || demand.z > demand.y ||
        (demand.z != 0u && window.packedResidentQueries == 0u))
        return false;

    // x = 页数，y = 实际记录数，z = 实际查询数。发丝前缀先借用介质区域，
    // 接着表面前缀按记录重写同一区域，两者不同时存活。
    const uint pixels = demand.x * tilePixels;
    const uint mediaSlots = max(demand.y, pixels * VANS_TRANSPARENCY_FRONT_LAYER_COUNT);
    uint cursor = window.captureCountOffset;
    const uint end = window.packedArenaEnd;
    uint unused, resolveOffset, mediaOffset = 0u, queryOffset = 0u, suffixOffset = 0u;
    if (!TransparencyReservePackedWords(cursor,end,pixels,3u,unused) ||
        !TransparencyReservePackedWords(cursor,end,pixels,VANS_TRANSPARENCY_RESOLVE_STATE_WORDS,resolveOffset))
        return false;
    if (window.packedMedia != 0u &&
        !TransparencyReservePackedWords(cursor,end,mediaSlots,VANS_TRANSPARENCY_MEDIA_QUERY_WORDS,mediaOffset))
        return false;
    if (window.packedResidentQueries != 0u &&
        (!TransparencyReservePackedWords(cursor,end,1u,1u,unused) ||
         !TransparencyReservePackedWords(cursor,end,demand.z,VANS_TRANSPARENCY_QUERY_PAYLOAD_WORDS,queryOffset) ||
         !TransparencyReservePackedWords(cursor,end,pixels,VANS_TRANSPARENCY_SUFFIX_ENTRY_WORDS,suffixOffset)))
        return false;
    packedLayout = TransparencyPackedLayout(pixels, resolveOffset, mediaOffset, queryOffset, suffixOffset);
    return true;
}
#endif
