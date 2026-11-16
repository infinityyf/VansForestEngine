#include "GIRegionCapacity.h"
#ifndef GI_RECEIVER_VISIBILITY_DATA_GLSL
#define GI_RECEIVER_VISIBILITY_DATA_GLSL
const uint GI_RECEIVER_RAY_BUDGET = 131072u;
const uint GI_RECEIVER_FAIR_ANCHORS = 1024u;
const uint GI_RECEIVER_FAIR_RAYS = GI_RECEIVER_FAIR_ANCHORS * 16u;
const uint GI_RECEIVER_REFRESH_FRAMES = 32u;
const uint GI_RECEIVER_URGENT_RAYS = GI_RECEIVER_RAY_BUDGET - GI_RECEIVER_FAIR_RAYS;
const uint GI_RECEIVER_ALTERNATE_RECORDS = 2048u;
// Work: fair prefix, disoccluded/blocked-edge queue, stable-surface missing queue.
// Both queues stage at most URGENT_RAYS tasks; Trace consumes only one shared budget.
// counters: high requested, fair+high accepted, low requested, low accepted.
uint GI_ReceiverTaskIndex(uint ray, uvec4 counters)
{
    uint highEnd = GI_RECEIVER_FAIR_RAYS + min(counters.x, GI_RECEIVER_URGENT_RAYS);
    return ray < highEnd ? ray : GI_RECEIVER_RAY_BUDGET + ray - highEnd;
}
// 112 字节，固定16个身份。普通表面可同时缓存相邻层，双面表面保留前后半球。
// surface 始终保留真实射线的起点，复用不会更新检查时间或起点。
struct GIReceiverVisibilityRecord
{
    vec4 surface;
    uvec4 metadata; // firstRegion (diagnostic), traceFrame, knownMask, visibleMask
    uvec4 probes[4];
    vec4 anchor; // x：像素世界尺寸；y：地形；z：本帧备用记录序号加一；w：补测前 known/visible 位模式。
};
uint GI_ReceiverProbe(GIReceiverVisibilityRecord r, uint i) { return r.probes[i >> 2u][i & 3u]; }
// 一个身份包含区域和区域内槽位；相邻层相同槽号不是同一个 Probe。
uint GI_ReceiverProbeKey(uint region, uint probe) { return (region << 28u) | probe; }
uint GI_ReceiverProbeRegion(uint key) { return key >> 28u; }
uint GI_ReceiverProbeIndex(uint key) { return key & 0x0fffffffu; }
bool GI_ReceiverRegionInvalidated(uint region, uint regionMask)
{
    return region >= GI_MAX_REGION_COUNT || (regionMask & (1u << region)) != 0u;
}
bool GI_ReceiverSurfaceMatches(vec4 previous, vec4 position, vec3 normal, float material, float footprint)
{
    float scale = max(max(abs(position.x), abs(position.y)), abs(position.z));
    // 对遮挡历史额外限制切向漂移，不能让深度容差成为沿墙滑动的无限复用半径。
    float positionTolerance = max(footprint * 2.5, max(1e-5, scale * 4.7683716e-7));
    return length(previous.xyz - position.xyz) <= positionTolerance &&
        SSGI_HistorySurfaceMatches(previous, position, normal, normal, material, footprint);
}
#endif
