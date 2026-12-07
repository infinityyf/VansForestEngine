#ifndef GI_PROBE_LAYOUT_DATA_GLSL
#define GI_PROBE_LAYOUT_DATA_GLSL
#include "GIProbeFrustum.h"
#include "GIProbeLayoutBindings.h"
#ifndef GI_LAYOUT_ACCESS
#define GI_LAYOUT_ACCESS readonly
#endif
layout(set = GI_LAYOUT_SET, binding = GI_LAYOUT_BINDING, std430) GI_LAYOUT_ACCESS buffer GIProbeLayoutBuffer
{
    uvec4 words[];
} giLayout[GI_PROBE_LAYOUT_BUFFER_COUNT];
const uint GI_INVALID_ADDRESS = 0xffffffffu;
const uint GI_PARENT_CELL_BIT = 0x80000000u;
#ifdef GI_LAYOUT_LOCAL_QUERY_CACHE
// Private to one invocation and one immutable topology binding. No cross-frame cache.
uint giLookupCachedRegion=GI_INVALID_ADDRESS,giLookupCachedNode=GI_INVALID_ADDRESS;
vec3 giLookupCachedMinimum=vec3(0.0),giLookupCachedMaximum=vec3(0.0);
#endif
bool GI_LayoutIsFixedWorld() { return giLayout[GI_PROBE_LAYOUT_STATE].words[4].y == 0x46574447u; }
// 页表只改变图集/历史地址，接收点可见性与状态仍使用稳定的逻辑 ID。
uint GI_AtlasPhysicalProbe(uint region,uint probe)
{
    uint directory=giLayout[GI_PROBE_LAYOUT_STATE].words[4].x;
    if(directory==0u)return probe; // 完整驻留布局使用恒等映射。
    uvec4 entry=giLayout[GI_PROBE_LAYOUT_STATE].words[directory+region];uint page=probe/256u;
    if (entry.w == 0x4657534cu)
        return probe < entry.z ? giLayout[GI_PROBE_LAYOUT_STATE].words[directory+entry.x+probe/4u][probe%4u] : GI_INVALID_ADDRESS;
    if(page>=entry.z)return 0xffffffffu;
    uint layer=giLayout[GI_PROBE_LAYOUT_STATE].words[directory+entry.x+page/4u][page%4u];
    return layer==0xffffffffu?layer:layer*256u+probe%256u;
}
uint GI_ProbeStateAddress(uint region,uint probe)
{ return GI_LayoutIsFixedWorld() ? GI_AtlasPhysicalProbe(region,probe) : probe; }
uint GI_ProbeStateAddressFromAtlas(uint probe,uint physical)
{ return GI_LayoutIsFixedWorld() ? physical : probe; }
// 同一次查询已解析物理槽时直接读取 generation；legacy 状态仍使用逻辑 probe 地址。
uint GI_ProbeSlotGenerationAtPhysical(uint slot)
{
    if (!GI_LayoutIsFixedWorld()) return 0u;
    if(slot==GI_INVALID_ADDRESS)return 0u;
    uint directory=giLayout[GI_PROBE_LAYOUT_STATE].words[4].x;
    uint offset=giLayout[GI_PROBE_LAYOUT_STATE].words[directory+1u].x;
    return giLayout[GI_PROBE_LAYOUT_STATE].words[directory+offset+slot].y;
}
uint GI_ProbeSlotGeneration(uint region,uint probe)
{
    if (!GI_LayoutIsFixedWorld()) return 0u;
    return GI_ProbeSlotGenerationAtPhysical(GI_AtlasPhysicalProbe(region,probe));
}
uint GI_ProbeLogicalAtSlot(uint slot)
{
    if(!GI_LayoutIsFixedWorld())return slot;
    uint directory=giLayout[GI_PROBE_LAYOUT_STATE].words[4].x;
    uvec4 slots=giLayout[GI_PROBE_LAYOUT_STATE].words[directory+1u];
    return slot<slots.y?giLayout[GI_PROBE_LAYOUT_STATE].words[directory+slots.x+slot].x:GI_INVALID_ADDRESS;
}
uint GI_LayoutRegionCount() { return giLayout[GI_PROBE_LAYOUT_STATE].words[0].y; }
uvec4 GI_LayoutRegionWord(uint region, uint slot)
{ return giLayout[GI_PROBE_LAYOUT_STATE].words[giLayout[GI_PROBE_LAYOUT_STATE].words[0].z + region * 5u + slot]; }
vec4 GI_LayoutRegionMin(uint region) { return uintBitsToFloat(GI_LayoutRegionWord(region, 0u)); }
vec4 GI_LayoutRegionSize(uint region) { return uintBitsToFloat(GI_LayoutRegionWord(region, 1u)); }
vec4 GI_LayoutRegionTrace(uint region) { return uintBitsToFloat(GI_LayoutRegionWord(region, 4u)); }
bool GI_LayoutRegionUsesWorld(uint region) { return GI_LayoutRegionTrace(region).w>0.5; }
uint GI_LayoutProbeCount(uint region) { return GI_LayoutRegionWord(region, 3u).w; }
bool GI_LayoutRegionScrolls(uint region)
{ return region < GI_LayoutRegionCount() && giLayout[GI_PROBE_LAYOUT_STATE].words[3].w != 0u && giLayout[GI_PROBE_LAYOUT_STATE].words[giLayout[GI_PROBE_LAYOUT_STATE].words[3].w + region * 2u].w != 0u; }
bool GI_LayoutRegionIsSparse(uint region)
{ return region < GI_LayoutRegionCount() && (giLayout[GI_PROBE_LAYOUT_STATE].words[0].x & (1u << region)) != 0u; }
uvec3 GI_LayoutRingOffset(uint region) { return giLayout[GI_PROBE_LAYOUT_STATE].words[giLayout[GI_PROBE_LAYOUT_STATE].words[3].w + region * 2u].xyz; }
// 参数 UBO 的固定作者边界不能覆盖运行时滚动后的查询范围。
void GI_LayoutQueryBounds(uint region, inout ivec3 counts, inout vec3 minimum, inout vec3 size)
{
    if (!GI_LayoutRegionScrolls(region) && !GI_LayoutIsFixedWorld()) return;
    counts = ivec3(GI_LayoutRegionWord(region, 2u).xyz);
    minimum = GI_LayoutRegionMin(region).xyz; size = GI_LayoutRegionSize(region).xyz;
}
void GI_LayoutBlendBounds(uint region, inout vec3 minimum, inout vec3 size)
{
    if (GI_LayoutIsFixedWorld())
    { minimum = GI_LayoutRegionMin(region).xyz; size = GI_LayoutRegionSize(region).xyz; return; }
    if (!GI_LayoutRegionScrolls(region)) return;
    vec4 gridMinimum = GI_LayoutRegionMin(region);
    size = GI_LayoutRegionSize(region).xyz - vec3(4.0 * gridMinimum.w);
    vec3 center = uintBitsToFloat(giLayout[GI_PROBE_LAYOUT_STATE].words[giLayout[GI_PROBE_LAYOUT_STATE].words[3].w + region * 2u + 1u]).xyz;
    minimum = center - size * 0.5;
}
uint GI_LayoutRegularAddress(uint region, ivec3 logical, ivec3 counts)
{
    if (GI_LayoutRegionScrolls(region)) logical = ivec3((uvec3(logical) + GI_LayoutRingOffset(region)) % uvec3(counts));
    return uint((logical.z * counts.y + logical.y) * counts.x + logical.x);
}
vec4 GI_LayoutPosition(uint region, uint localProbe)
{
    if (GI_LayoutRegionScrolls(region))
    {
        uvec3 counts = GI_LayoutRegionWord(region, 2u).xyz;
        uvec3 physical = uvec3(localProbe % counts.x, (localProbe / counts.x) % counts.y, localProbe / (counts.x * counts.y));
        uvec3 logical = (physical + counts - GI_LayoutRingOffset(region)) % counts;
        vec4 minimum = GI_LayoutRegionMin(region);
        return vec4(minimum.xyz + (vec3(logical) + 0.5) * minimum.w, minimum.w);
    }
    uint globalProbe = GI_LayoutRegionWord(region, 3u).z + localProbe;
    return uintBitsToFloat(giLayout[GI_PROBE_LAYOUT_TOPOLOGY].words[giLayout[GI_PROBE_LAYOUT_STATE].words[1].z + globalProbe * 2u]);
}
// 同一帧所有世界查询共用无 jitter 主相机与基础间距；不改变任何固定世界位置。
vec4 GI_FixedWorldView()
{
    uint directory=giLayout[GI_PROBE_LAYOUT_STATE].words[4].x;
    return uintBitsToFloat(giLayout[GI_PROBE_LAYOUT_STATE].words[directory+giLayout[GI_PROBE_LAYOUT_STATE].words[directory+2u].z+4u]);
}
float GI_FixedWorldQueryLevel(vec3 receivingPosition)
{
    vec4 view=GI_FixedWorldView();
    // 离线查询未发布相机时保持最细参考，不把零初始化数据当成有效视图。
    if(view.w<=0.0)return 0.0;
    float maximum=log2(max(1.0,GI_LayoutRegionMin(0u).w/view.w));
    return clamp(log2(max(1.0,distance(receivingPosition,view.xyz)/(16.0*view.w))),0.0,maximum);
}
vec3 GI_LayoutProbePosition(uint region, uint localProbe, ivec3 counts, vec3 minimum, vec3 spacing)
{
    if (GI_LayoutRegionIsSparse(region) || GI_LayoutRegionScrolls(region)) return GI_LayoutPosition(region, localProbe).xyz;
    ivec3 p = ivec3(int(localProbe) % counts.x, (int(localProbe) / counts.x) % counts.y, int(localProbe) / (counts.x * counts.y));
    return minimum + (vec3(p) + 0.5) * spacing;
}
float GI_LayoutVisibilityRange(uint region, uint localProbe)
{
    if (GI_LayoutRegionScrolls(region))
    {
        float spacing = GI_LayoutRegionMin(region).w;
        return length(vec3(spacing)) + 0.45 * spacing;
    }
    uint globalProbe = GI_LayoutRegionWord(region, 3u).z + localProbe;
    return uintBitsToFloat(giLayout[GI_PROBE_LAYOUT_TOPOLOGY].words[giLayout[GI_PROBE_LAYOUT_STATE].words[1].z + globalProbe * 2u + 1u].y);
}
mat4 GI_FixedWorldViewProjection()
{
    uint directory=giLayout[GI_PROBE_LAYOUT_STATE].words[4].x,frustum=directory+giLayout[GI_PROBE_LAYOUT_STATE].words[directory+2u].z;
    return mat4(uintBitsToFloat(giLayout[GI_PROBE_LAYOUT_STATE].words[frustum]),uintBitsToFloat(giLayout[GI_PROBE_LAYOUT_STATE].words[frustum+1u]),
        uintBitsToFloat(giLayout[GI_PROBE_LAYOUT_STATE].words[frustum+2u]),uintBitsToFloat(giLayout[GI_PROBE_LAYOUT_STATE].words[frustum+3u]));
}
bool GI_ProbeWithinStrictFrustum(uint region,uint probe,vec3 traceOffset)
{
    if(!GI_LayoutIsFixedWorld())return true;
    if(region>=GI_LayoutRegionCount() || probe>=GI_LayoutProbeCount(region))return false;
    mat4 viewProjection=GI_FixedWorldViewProjection();
    vec3 base=GI_LayoutPosition(region,probe).xyz;
    return GI_ProbeCenterInView(viewProjection,base) && GI_ProbeCenterInView(viewProjection,base+traceOffset);
}
// 纯空间判据：传输需求在写入 current request 之前也必须能调用。
bool GI_ProbeWithinSupportEnvelope(uint region,uint probe,vec3 traceOffset)
{
    if(!GI_LayoutIsFixedWorld())return true;
    if(region>=GI_LayoutRegionCount() || probe>=GI_LayoutProbeCount(region))return false;
    uint directory=giLayout[GI_PROBE_LAYOUT_STATE].words[4].x,frustum=directory+giLayout[GI_PROBE_LAYOUT_STATE].words[directory+2u].z;
    float reach=GI_LayoutVisibilityRange(region,probe),bias=GI_LayoutRegionSize(region).w;
    if(isnan(reach) || isinf(reach) || reach<0.0 || isnan(bias) || isinf(bias))return false;
    // reach 已由最终 leaf/parent stencil 加过 0.45*source spacing，不重复扩大 relocation。
    float radius=reach+max(bias,0.0);
    vec2 guard=uintBitsToFloat(giLayout[GI_PROBE_LAYOUT_STATE].words[frustum+5u]).xy;
    vec3 base=GI_LayoutPosition(region,probe).xyz;
    mat4 viewProjection=GI_FixedWorldViewProjection();
    return GI_ProbeCenterInSupportView(viewProjection,base,radius,guard) &&
        GI_ProbeCenterInSupportView(viewProjection,base+traceOffset,radius,guard);
}
bool GI_ProbeHasCurrentRequest(uint region,uint probe)
{
    if(!GI_LayoutIsFixedWorld())return true;
    if(region>=GI_LayoutRegionCount() || probe>=GI_LayoutProbeCount(region))return false;
    uint directory=giLayout[GI_PROBE_LAYOUT_STATE].words[4].x,physical=GI_AtlasPhysicalProbe(region,probe);
    uvec4 pool=giLayout[GI_PROBE_LAYOUT_STATE].words[directory+1u];
    if(physical==GI_INVALID_ADDRESS || physical>=pool.y)return false;
    uint frame=giLayout[GI_PROBE_LAYOUT_STATE].words[directory+pool.z].z;
    uvec4 slot=giLayout[GI_PROBE_LAYOUT_STATE].words[directory+pool.x+physical];
    return frame!=0u && slot.x==probe && slot.z==frame;
}
bool GI_ProbeUpdateEligible(uint region,uint probe,vec3 traceOffset)
{
    return !GI_LayoutIsFixedWorld() || (GI_ProbeHasCurrentRequest(region,probe) &&
        GI_ProbeWithinSupportEnvelope(region,probe,traceOffset));
}
uint GI_LayoutLocateRoot(uint region, vec3 worldPos)
{
#ifdef GI_LAYOUT_LOCAL_QUERY_CACHE
    // A direct root lookup invalidates any leaf proof before replacing its bounds.
    giLookupCachedNode=GI_INVALID_ADDRESS;
#endif
    if (region >= GI_LayoutRegionCount() || any(isnan(worldPos)) || any(isinf(worldPos))) return GI_INVALID_ADDRESS;
    vec4 minimum = GI_LayoutRegionMin(region);
    vec3 size = GI_LayoutRegionSize(region).xyz;
    uvec4 roots = GI_LayoutRegionWord(region, 2u);
    if (any(equal(roots.xyz, uvec3(0))) || any(lessThan(worldPos, minimum.xyz)) ||
        any(greaterThan(worldPos, minimum.xyz + size))) return GI_INVALID_ADDRESS;
    vec3 coordinate = (worldPos - minimum.xyz) / minimum.w;
    uvec3 root = min(uvec3(coordinate), roots.xyz - 1u);
    // 根索引的除法可能在边界舍入到邻格；fma 与布局的世界格点保持一次舍入。
    vec3 rootMinimum = fma(vec3(root), vec3(minimum.w), minimum.xyz);
    root -= uvec3(lessThan(worldPos, rootMinimum)) * uvec3(greaterThan(root, uvec3(0)));
    vec3 nextMinimum = fma(vec3(root + 1u), vec3(minimum.w), minimum.xyz);
    root += uvec3(greaterThanEqual(worldPos, nextMinimum)) * uvec3(lessThan(root + 1u, roots.xyz));
#ifdef GI_LAYOUT_LOCAL_QUERY_CACHE
    giLookupCachedMinimum=max(fma(vec3(root),vec3(minimum.w),minimum.xyz),minimum.xyz);
    giLookupCachedMaximum=min(fma(vec3(root+1u),vec3(minimum.w),minimum.xyz),minimum.xyz+size);
#endif
    uint node=GI_INVALID_ADDRESS;
    if(GI_LayoutIsFixedWorld())
    {
        uint hash=root.x*73856093u^root.y*19349663u^root.z*83492791u;
        hash^=hash>>16u;hash*=0x7feb352du;hash^=hash>>15u;hash*=0x846ca68bu;hash^=hash>>16u;
        uint mask=giLayout[GI_PROBE_LAYOUT_STATE].words[4].w,slot=hash&mask;
        for(uint hop=0u;hop<=mask;++hop)
        {
            uvec4 entry=giLayout[GI_PROBE_LAYOUT_TOPOLOGY].words[giLayout[GI_PROBE_LAYOUT_STATE].words[4].z+slot];
            if(entry.w==GI_INVALID_ADDRESS)break;
            if(all(equal(entry.xyz,root))){node=entry.w;break;}
            slot=(slot+1u)&mask;
        }
    }
    else
    {
        uint address = roots.w + (root.z * roots.y + root.y) * roots.x + root.x;
        node = giLayout[GI_PROBE_LAYOUT_TOPOLOGY].words[giLayout[GI_PROBE_LAYOUT_STATE].words[0].w + address / 4u][address % 4u];
    }
    return node;
}
uint GI_LayoutLocateNode(uint region, vec3 worldPos)
{
#ifdef GI_LAYOUT_LOCAL_QUERY_CACHE
    // The exact half-open domain follows the same root and octant comparisons below.
    if(giLookupCachedNode!=GI_INVALID_ADDRESS && region==giLookupCachedRegion &&
        all(greaterThanEqual(worldPos,giLookupCachedMinimum)) && all(lessThan(worldPos,giLookupCachedMaximum)))
        return giLookupCachedNode;
#endif
    uint node = GI_LayoutLocateRoot(region, worldPos);
    if (node == GI_INVALID_ADDRESS) return GI_INVALID_ADDRESS;
    uint maxDepth = min(GI_LayoutRegionWord(region, 3u).x, 24u);
    for (uint depth = 0u; node != GI_INVALID_ADDRESS && depth <= maxDepth; ++depth)
    {
        uvec4 entry = giLayout[GI_PROBE_LAYOUT_TOPOLOGY].words[giLayout[GI_PROBE_LAYOUT_STATE].words[1].x + node * 2u];
#ifdef GI_LAYOUT_LOCAL_QUERY_CACHE
        giLookupCachedRegion=region;
        giLookupCachedNode=node;
#endif
        if ((entry.x & 0x80000000u) != 0u)
            return node;
        uvec3 upper = uvec3(greaterThanEqual(worldPos, uintBitsToFloat(entry.yzw)));
#ifdef GI_LAYOUT_LOCAL_QUERY_CACHE
        vec3 split=uintBitsToFloat(entry.yzw);
        bvec3 high=greaterThanEqual(worldPos,split);
        giLookupCachedMinimum=mix(giLookupCachedMinimum,max(giLookupCachedMinimum,split),high);
        giLookupCachedMaximum=mix(min(giLookupCachedMaximum,split),giLookupCachedMaximum,high);
#endif
        node = entry.x + upper.x + 2u * upper.y + 4u * upper.z;
    }
#ifdef GI_LAYOUT_LOCAL_QUERY_CACHE
    giLookupCachedNode=GI_INVALID_ADDRESS;
#endif
    return GI_INVALID_ADDRESS;
}
uint GI_LayoutNodeLeaf(uint node)
{
    if (node == GI_INVALID_ADDRESS) return GI_INVALID_ADDRESS;
    uint entry = giLayout[GI_PROBE_LAYOUT_TOPOLOGY].words[giLayout[GI_PROBE_LAYOUT_STATE].words[1].x + node * 2u].x;
    return entry == GI_INVALID_ADDRESS || (entry & GI_PARENT_CELL_BIT) == 0u ? GI_INVALID_ADDRESS : entry & 0x7fffffffu;
}
uvec2 GI_LayoutNodeLighting(uint node)
{ return giLayout[GI_PROBE_LAYOUT_TOPOLOGY].words[giLayout[GI_PROBE_LAYOUT_STATE].words[1].x + node * 2u + 1u].xy; }
uint GI_LayoutNodeNeighborCell(uint node)
{
    uint encoded=giLayout[GI_PROBE_LAYOUT_TOPOLOGY].words[giLayout[GI_PROBE_LAYOUT_STATE].words[1].x + node * 2u + 1u].z;
    return encoded==0u?GI_INVALID_ADDRESS:GI_PARENT_CELL_BIT|(encoded-1u);
}
uint GI_LayoutLocateLeaf(uint region, vec3 worldPos)
{ return GI_LayoutNodeLeaf(GI_LayoutLocateNode(region, worldPos)); }
uint GI_LayoutCellAddress(uint cell)
{
    uint base = (cell & GI_PARENT_CELL_BIT) != 0u ? giLayout[GI_PROBE_LAYOUT_STATE].words[3].y : giLayout[GI_PROBE_LAYOUT_STATE].words[1].y;
    return base + (cell & 0x7fffffffu) * 4u;
}
vec4 GI_LayoutCellMinimum(uint cell)
{ return uintBitsToFloat(giLayout[GI_PROBE_LAYOUT_TOPOLOGY].words[GI_LayoutCellAddress(cell)]); }
uint GI_LayoutCellProbe(uint region, uint leaf, uint corner)
{
    uint globalProbe = giLayout[GI_PROBE_LAYOUT_TOPOLOGY].words[GI_LayoutCellAddress(leaf) + 1u + corner / 4u][corner % 4u];
    return globalProbe == GI_INVALID_ADDRESS ? GI_INVALID_ADDRESS : globalProbe - GI_LayoutRegionWord(region, 3u).z;
}
// Read the two immutable probe words once when consuming all eight corners.
void GI_LayoutCellProbes(uint region, uint cell, out uvec4 lower, out uvec4 upper)
{
    uint address = GI_LayoutCellAddress(cell);
    uint base = GI_LayoutRegionWord(region, 3u).z;
    uvec4 globalLower = giLayout[GI_PROBE_LAYOUT_TOPOLOGY].words[address + 1u];
    uvec4 globalUpper = giLayout[GI_PROBE_LAYOUT_TOPOLOGY].words[address + 2u];
    lower = mix(globalLower - base, globalLower, equal(globalLower, uvec4(GI_INVALID_ADDRESS)));
    upper = mix(globalUpper - base, globalUpper, equal(globalUpper, uvec4(GI_INVALID_ADDRESS)));
}
// 先把八个几何角点的三线性权重映射到真实探针，随后各探针仍使用自己的可见性与状态。
void GI_LayoutCellWeights(uint leaf, vec3 fraction, out vec4 lower, out vec4 upper)
{
    lower = vec4(0.0); upper = vec4(0.0);
    for (uint corner = 0u; corner < 8u; ++corner)
    {
        vec3 side = vec3(corner & 1u, (corner >> 1u) & 1u, (corner >> 2u) & 1u);
        vec3 blend = mix(1.0 - fraction, fraction, side);
        if (corner < 4u) lower[corner] = blend.x * blend.y * blend.z;
        else upper[corner - 4u] = blend.x * blend.y * blend.z;
    }
    uint stencil = giLayout[GI_PROBE_LAYOUT_TOPOLOGY].words[GI_LayoutCellAddress(leaf) + 3u].w;
    if (stencil == GI_INVALID_ADDRESS) return;
    vec4 cornerLower = lower, cornerUpper = upper;
    uint address = giLayout[GI_PROBE_LAYOUT_STATE].words[1].w + stencil * 16u;
    for (uint slot = 0u; slot < 8u; ++slot)
    {
        float weight = dot(uintBitsToFloat(giLayout[GI_PROBE_LAYOUT_TOPOLOGY].words[address + slot * 2u]), cornerLower)
            + dot(uintBitsToFloat(giLayout[GI_PROBE_LAYOUT_TOPOLOGY].words[address + slot * 2u + 1u]), cornerUpper);
        if (slot < 4u) lower[slot] = weight;
        else upper[slot - 4u] = weight;
    }
}
// 接收点只应用配置的法线偏移，不随叶层级或 probe 间距扩大。
// 先确定真实查询位置，再只寻址一次；不能把偏移截断在未偏移位置所在的叶盒内。
// One owned arithmetic expression shared by the original validated lookup and
// Demand's exact-position comparison. No validation or return-control-flow copy.
vec3 GI_LayoutOffsetSamplePosition(vec3 worldPos, vec3 normal, float normalBias, vec3 minimum, vec3 maximum)
{
    return clamp(worldPos + normal * max(normalBias, 0.0), minimum, maximum);
}
uint GI_LayoutLocateSampleNode(uint region, vec3 worldPos, vec3 normal, float normalBias, out vec3 samplePos)
{
    samplePos = vec3(0.0);
    if (region >= GI_LayoutRegionCount() || any(isnan(worldPos)) || any(isinf(worldPos)) ||
        any(isnan(normal)) || any(isinf(normal)) || isnan(normalBias) || isinf(normalBias)) return GI_INVALID_ADDRESS;
    vec4 minimum = GI_LayoutRegionMin(region);
    vec3 maximum = minimum.xyz + GI_LayoutRegionSize(region).xyz;
    if (any(lessThan(worldPos, minimum.xyz)) || any(greaterThan(worldPos, maximum))) return GI_INVALID_ADDRESS;
    samplePos = GI_LayoutOffsetSamplePosition(worldPos, normal, normalBias, minimum.xyz, maximum);
    return GI_LayoutLocateNode(region, samplePos);
}
uint GI_LayoutLocateSample(uint region, vec3 worldPos, vec3 normal, float normalBias, out vec3 samplePos)
{ return GI_LayoutNodeLeaf(GI_LayoutLocateSampleNode(region, worldPos, normal, normalBias, samplePos)); }
// 作者区域数量有固定上限；空间细分数量不进入此循环。
uint GI_LayoutSelectRegion(vec3 worldPos)
{
    if (any(isnan(worldPos)) || any(isinf(worldPos))) return GI_INVALID_ADDRESS;
    uint best = GI_INVALID_ADDRESS;
    float bestPriority = -3.402823e38;
    float bestWeight = -1.0;
    for (uint region = 0u; region < GI_LayoutRegionCount(); ++region)
    {
        vec3 minimum = GI_LayoutRegionMin(region).xyz;
        vec3 size = GI_LayoutRegionSize(region).xyz;
        GI_LayoutBlendBounds(region, minimum, size);
        vec3 edge = min(worldPos - minimum, minimum + size - worldPos);
        if (any(lessThan(edge, vec3(0.0)))) continue;
        vec4 trace = GI_LayoutRegionTrace(region);
        float weight = trace.y > 0.0 ? clamp(min(edge.x, min(edge.y, edge.z)) / trace.y, 0.0, 1.0) : 1.0;
        if (trace.z > bestPriority || (trace.z == bestPriority && weight > bestWeight))
        { best = region; bestPriority = trace.z; bestWeight = weight; }
    }
    return best;
}
#endif
