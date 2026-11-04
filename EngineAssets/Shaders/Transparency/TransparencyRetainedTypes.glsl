#ifndef VANS_TRANSPARENCY_RETAINED_TYPES_GLSL
#define VANS_TRANSPARENCY_RETAINED_TYPES_GLSL
const uint TRANSPARENCY_RANGE_EMPTY = 0u;
const uint TRANSPARENCY_RANGE_COMPLETE = 1u;
const uint TRANSPARENCY_RANGE_REPLAY = 2u;
const uint TRANSPARENCY_RANGE_INVALID = 3u;
struct TransparencyRetainedRange
{
    uint frontStart;
    uint frontCount;
    uint protectedStart;
    uint protectedCount;
    uint status;
};
uint TransparencyRetainedSlot(TransparencyRetainedRange range,uint layer)
{
    return layer < range.frontCount ? range.frontStart + layer : range.protectedStart + layer-range.frontCount;
}
#endif
