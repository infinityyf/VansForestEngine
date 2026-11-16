#ifndef GI_RECEIVER_VISIBILITY_READ_GLSL
#define GI_RECEIVER_VISIBILITY_READ_GLSL
#include "../Common/Common.glsl"
#include "GIReceiverVisibilityData.glsl"
layout(set = 1, binding = GI_RECEIVER_BINDING, std430) readonly buffer ReceiverVisibility
{
    uvec4 receiverHeader; // enabled, cacheWidth, cacheHeight, alternate count
    GIReceiverVisibilityRecord receiverRecords[];
};
GIReceiverVisibilityRecord receiverRecord;
bool receiverRecordValid = false;
bool receiverRecordAlternate = false;
// 单次区域查询的实际贡献纠正，由区域/薄叶混合按原光照权重传递。
vec3 receiverLightingCorrection = vec3(0.0);
int GI_FindReceiverRecord(ivec2 base, ivec2 size, vec4 position, vec3 normal,
    float material, float footprint, bool alternate)
{
    float bestDistance = 3.402823e38;
    int nearest = -1;
    for (int y = 0; y < 2; ++y)
    for (int x = 0; x < 2; ++x)
    {
        ivec2 tap = base + ivec2(x,y);
        if (any(lessThan(tap,ivec2(0))) || any(greaterThanEqual(tap,size))) continue;
        int index = tap.y * size.x + tap.x;
        if (alternate)
        {
            uint link = uint(receiverRecords[index].anchor.z);
            if (link == 0u || link > min(receiverHeader.w, GI_RECEIVER_ALTERNATE_RECORDS)) continue;
            index = size.x * size.y + int(link - 1u);
            if (index >= receiverRecords.length()) continue;
        }
        if (receiverRecords[index].metadata.z == 0u) continue;
        vec4 surface = receiverRecords[index].surface;
        if (!GI_ReceiverSurfaceMatches(surface, position, normal, material, footprint * 2.0)) continue;
        vec3 delta = surface.xyz - position.xyz;
        float distanceSquared = dot(delta, delta);
        if (distanceSquared >= bestDistance) continue;
        bestDistance = distanceSquared;
        nearest = index;
    }
    return nearest;
}
// 优先原接收点。备用也要求同局部表面，不插值遮挡位。
void GI_SetReceiverVisibility(ivec2 pixel, vec4 position, vec3 normal, float material, float footprint)
{
#ifdef GI_RECEIVER_BIAS_READ_GLSL
    GI_SetReceiverBias(pixel,position,normal,material,footprint);
#endif
    receiverRecordValid = false;
    receiverRecordAlternate = false;
    receiverLightingCorrection = vec3(0.0);
    if (receiverHeader.x == 0u) return;
    ivec2 size = ivec2(receiverHeader.yz);
    ivec2 base = ivec2(floor((vec2(pixel) - 2.0) * 0.25));
    int nearest = GI_FindReceiverRecord(base, size, position, normal, material, footprint, false);
    if (nearest < 0 && receiverHeader.w != 0u && material == float(MATERIAL_ID_TREE))
    {
        nearest = GI_FindReceiverRecord(base, size, position, normal, material, footprint, true);
        receiverRecordAlternate = nearest >= 0;
    }
    if (nearest >= 0)
    {
        receiverRecord = receiverRecords[nearest];
        receiverRecordValid = true;
    }
}
uint GI_ReceiverKeyMask(uvec4 keys, uint key)
{
    uvec4 equalKeys = uvec4(equal(keys, uvec4(key)));
    return equalKeys.x | (equalKeys.y << 1u) | (equalKeys.z << 2u) | (equalKeys.w << 3u);
}
uint GI_ReceiverKnownProbeBit(uint region, uint probe)
{
    if (!receiverRecordValid) return 0u;
    uint key = GI_ReceiverProbeKey(region, probe);
    uint matched = GI_ReceiverKeyMask(receiverRecord.probes[0], key) |
        (GI_ReceiverKeyMask(receiverRecord.probes[1], key) << 4u) |
        (GI_ReceiverKeyMask(receiverRecord.probes[2], key) << 8u) |
        (GI_ReceiverKeyMask(receiverRecord.probes[3], key) << 12u);
    uint known = receiverRecord.metadata.z & matched;
    return known != 0u ? 1u << uint(findLSB(known)) : 0u;
}
vec2 GI_ReceiverKnownProbeVisibility(uint bit, float missingPrevious)
{
    float current = (receiverRecord.metadata.w & bit) != 0u ? 1.0 : 0.0;
    uint previous = floatBitsToUint(receiverRecord.anchor.w);
    float before = (previous & bit) != 0u ?
        ((previous & (bit << 16u)) != 0u ? 1.0 : 0.0) : missingPrevious;
    return vec2(current, before);
}
// x 为当前估计，y 为本帧补测前的估计。缺项本身不代表光照改变。
vec2 GI_ReceiverProbeVisibility(uint region, uint probe, float momentsVisibility)
{
    if (receiverRecordAlternate) return vec2(momentsVisibility);
    uint bit = GI_ReceiverKnownProbeBit(region, probe);
    return bit != 0u ? GI_ReceiverKnownProbeVisibility(bit, momentsVisibility) : vec2(momentsVisibility);
}
// Cross-cell coverage requires a real receiver ray and a usable distance-moment estimate.
bool GI_ReceiverNeighborProbeVisibility(uint region, uint probe, float momentsVisibility,
    float facingSquared, out vec2 visibility)
{
    uint bit = GI_ReceiverKnownProbeBit(region, probe);
    if (bit == 0u)
    {
        visibility = vec2(0.0);
        return false;
    }
    visibility = GI_ReceiverKnownProbeVisibility(bit, 0.0) * momentsVisibility;
    visibility *= step(vec2(0.05), visibility * facingSquared);
    return true;
}
#define GI_RECEIVER_VISIBILITY
#endif
