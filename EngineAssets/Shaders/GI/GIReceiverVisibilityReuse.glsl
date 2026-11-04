#ifndef GI_RECEIVER_VISIBILITY_REUSE_GLSL
#define GI_RECEIVER_VISIBILITY_REUSE_GLSL
#include "GIReceiverVisibilityProbeReuse.glsl"
void GI_ConsiderReceiverHistory(GIReceiverVisibilityRecord old, vec4 position, vec3 normal,
    float material, float footprint, uint count, uint maximumAge,
    inout GIReceiverVisibilityRecord record, inout float bestDistance)
{
    if (old.anchor.y != record.anchor.y ||
        old.metadata.z == 0u ||
        frame.z - old.metadata.y > maximumAge ||
        !GI_ReceiverSurfaceMatches(old.surface, position, normal, material, footprint)) return;
    uint bestCoverage = uint(bitCount(record.metadata.z));
    float distance = length(old.surface.xyz - position.xyz);
    // 身份求交只能减少已有位；不可能优于当前记录时不重复读取 probe 状态。
    uint maximumCoverage = min(count,uint(bitCount(old.metadata.z)));
    if (maximumCoverage < bestCoverage ||
        (maximumCoverage == bestCoverage && distance >= bestDistance)) return;
    uint known,visible;
    GI_ReuseProbeIntersection(old, record, count, known, visible);
    uint coverage = uint(bitCount(known));
    if (coverage == 0u || coverage < bestCoverage ||
        (coverage == bestCoverage && distance >= bestDistance)) return;
    bestDistance = distance;
    record.surface = old.surface;
    record.anchor = old.anchor;
    record.metadata.yzw = uvec3(old.metadata.y, known, visible);
}
void GI_SearchReceiverHistoryTap(ivec2 tap, vec4 position, vec3 normal, float material,
    float footprint, uint count, uint maximumAge,
    inout GIReceiverVisibilityRecord record, inout float bestDistance)
{
    if (any(lessThan(tap, ivec2(0))) || any(greaterThanEqual(tap, ivec2(frame.xy)))) return;
    GI_ConsiderReceiverHistory(history[tap.y * int(frame.x) + tap.x], position, normal,
        material, footprint, count, maximumAge, record, bestDistance);
}
#include "GIReceiverVisibilityExtendedSearch.glsl"
// 这里只判断补测优先级，不扩大真实记录的复用半径。四个同表面邻点均有
// 相同探针的完整遮挡证据才视为内部区域；缺项、边缘或身份变化仍及时重查。
bool GI_ReceiverNeighborhoodFullyBlocked(ivec2 base, vec4 position, vec3 normal, float material,
    float footprint, uint count, uint maximumAge, GIReceiverVisibilityRecord record)
{
    uint mask = (1u << count) - 1u;
    for (int y=0;y<2;++y) for (int x=0;x<2;++x)
    {
        ivec2 tap=base+ivec2(x,y);
        if (any(lessThan(tap,ivec2(0))) || any(greaterThanEqual(tap,ivec2(frame.xy)))) return false;
        GIReceiverVisibilityRecord old=history[tap.y*int(frame.x)+tap.x];
        if (old.metadata.z!=mask || old.metadata.w!=0u ||
            old.anchor.y!=record.anchor.y ||
            frame.z-old.metadata.y>maximumAge ||
            length(old.surface.xyz-position.xyz)>max(footprint*6.0,1e-5) ||
            !SSGI_HistorySurfaceMatches(old.surface,position,normal,normal,material,footprint)) return false;
        for (uint i=0u;i<count;++i)
            if (GI_ReceiverProbe(old,i)!=GI_ReceiverProbe(record,i)) return false;
    }
    return true;
}
#endif
