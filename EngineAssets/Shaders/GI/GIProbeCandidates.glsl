#ifndef GI_PROBE_CANDIDATES_GLSL
#define GI_PROBE_CANDIDATES_GLSL
// 光照查询与接收点可见性预计算共用候选集，避免两条路径在稀疏层级边界选到不同 probe。
struct GIProbeCandidates
{
    vec3 samplePosition;
    bool neighbor;
    uint probes[8];
    uint sourceCell; // Invalid for regular grids; otherwise the selected leaf/parent cell.
    float weights[8];
};
struct GIProbeCandidateLayers
{
    GIProbeCandidates fine,coarse;
    float coarseWeight;
};
// Position storage belongs to the query source, not to each returned corner.
// Cell candidates read one immutable xyz/spacing record when consumed. Regular
// candidates reconstruct the same clamped logical coordinate from effective bounds.
vec4 GI_CandidatePositionAndRange(uint region,uint probe,uint sourceCell,
    ivec3 counts,vec3 minimum,vec3 size)
{
    if(probe==0xffffffffu)return vec4(0.0);
#ifdef GI_PROBE_LAYOUT_DATA_GLSL
    vec4 stored=GI_LayoutPosition(region,probe);
    float range=length(vec3(stored.w));
    if(sourceCell!=0xffffffffu)return vec4(stored.xyz,range);
#endif
    ivec3 logical=ivec3(int(probe)%counts.x,(int(probe)/counts.x)%counts.y,int(probe)/(counts.x*counts.y));
#ifdef GI_PROBE_LAYOUT_DATA_GLSL
    if(GI_LayoutRegionScrolls(region))
        logical=ivec3((uvec3(logical)+uvec3(counts)-GI_LayoutRingOffset(region))%uvec3(counts));
#endif
    vec3 spacing=size/vec3(counts);
    vec3 position=minimum+(vec3(logical)+0.5)*spacing;
#ifdef GI_PROBE_LAYOUT_DATA_GLSL
    return vec4(position,range);
#else
    return vec4(position,length(spacing));
#endif
}

GIProbeCandidates GI_EmptyProbeCandidates(vec3 samplePosition)
{
    GIProbeCandidates result;
    result.samplePosition = samplePosition;
    result.neighbor = false;
    result.sourceCell = 0xffffffffu;
    for (uint i = 0u; i < 8u; ++i)
    { result.probes[i] = 0xffffffffu; result.weights[i] = 0.0; }
    return result;
}
#ifdef GI_PROBE_LAYOUT_DATA_GLSL
void GI_CellCandidateWeights(uint address,vec4 bounds,vec3 samplePos,out vec4 lower,out vec4 upper)
{
    vec3 fraction=clamp((samplePos-bounds.xyz)/bounds.w,vec3(0.0),vec3(1.0));
    GI_LayoutCellWeights(address,fraction,lower,upper);
}
GIProbeCandidates GI_GatherCellCandidates(uint region, uint cellAddress, vec3 samplePos)
{
    GIProbeCandidates result = GI_EmptyProbeCandidates(samplePos);
    result.sourceCell = cellAddress;
    vec4 cell = GI_LayoutCellMinimum(cellAddress);
    vec4 lower, upper;
    GI_CellCandidateWeights(cellAddress,cell,samplePos,lower,upper);
    uvec4 lowerProbes, upperProbes;
    GI_LayoutCellProbes(region, cellAddress, lowerProbes, upperProbes);
    for (uint i = 0u; i < 8u; ++i)
    {
        uint probe = i < 4u ? lowerProbes[i] : upperProbes[i - 4u];
        if (probe == GI_INVALID_ADDRESS) continue;
        float weight=i < 4u ? lower[i] : upper[i - 4u];
        // 缺页时使用完整粗层 stencil，避免只剩一个亮角点导致页边界光照偏移。
        if(weight>0.0 && !GI_LayoutIsFixedWorld() && GI_AtlasPhysicalProbe(region,probe)==GI_INVALID_ADDRESS)
            return GI_EmptyProbeCandidates(samplePos);
        result.probes[i] = probe;
        result.weights[i] = weight;
    }
    return result;
}
bool GI_HasCandidateAddresses(GIProbeCandidates candidates)
{
    for (uint i = 0u; i < 8u; ++i)
        if (candidates.probes[i] != GI_INVALID_ADDRESS && candidates.weights[i] > 0.0) return true;
    return false;
}
// Hierarchy selection only needs the address, weight and published identity.
// Only the chosen stencil is returned; consumers load positions when needed.
float GI_FixedWorldCellReadyFraction(uint region,uint address,vec4 cell,vec3 samplePos)
{
    vec4 lower,upper;
    GI_CellCandidateWeights(address,cell,samplePos,lower,upper);
    uvec4 lowerProbes,upperProbes;
    GI_LayoutCellProbes(region,address,lowerProbes,upperProbes);
    float spatial=0.0,ready=0.0;
    for(uint i=0u;i<8u;++i)
    {
        uint probe=i<4u?lowerProbes[i]:upperProbes[i-4u];
        float weight=i<4u?lower[i]:upper[i-4u];
        if(probe==GI_INVALID_ADDRESS || weight<=0.0)continue;
        spatial+=weight;
        uint physical=GI_AtlasPhysicalProbe(region,probe);
        if(physical==GI_INVALID_ADDRESS)continue;
        GIProbeState state=GI_LOAD_PROBE_STATE_AT_ADDRESS(region,physical);
        if(state.metadata.x==1u && state.metadata.w==GI_ProbeSlotGenerationAtPhysical(physical))ready+=weight;
    }
    return spatial>0.0?ready/spatial:-1.0;
}
GIProbeCandidateLayers GI_GatherFixedWorldCandidateLayers(uint region,vec3 worldPos,vec3 normal,float normalBias)
{
    vec3 samplePos;
    uint node=GI_LayoutLocateSampleNode(region,worldPos,normal,normalBias,samplePos);
    if(node==GI_INVALID_ADDRESS)
    {
        GIProbeCandidates empty=GI_EmptyProbeCandidates(samplePos);
        return GIProbeCandidateLayers(empty,empty,0.0);
    }

    float level=GI_FixedWorldQueryLevel(worldPos);
    vec4 view=GI_FixedWorldView();
    float minimum=view.w>0.0?view.w:GI_LayoutRegionMin(region).w/exp2(float(GI_LayoutRegionWord(region,3u).x));
    float desired=minimum*exp2(floor(level));
    float fineSpacing=0.0,bestReady=-1.0,coarseWeight=0.0;
    uint partialCell=GI_INVALID_ADDRESS,belowCell=GI_INVALID_ADDRESS;
    uint fineCell=GI_INVALID_ADDRESS,coarseCell=GI_INVALID_ADDRESS;
#if defined(GI_RECEIVER_VISIBILITY) || defined(GI_RECEIVER_VISIBILITY_PREPARE)
    uint neighborCell=GI_INVALID_ADDRESS;
#endif
    uint cell=GI_LayoutNodeLeaf(node);
    uint maximumDepth=min(GI_LayoutRegionWord(region,3u).x,24u);
    for(uint depth=0u;depth<=maximumDepth+1u;++depth)
    {
        if(cell!=GI_INVALID_ADDRESS)
        {
            vec4 bounds=GI_LayoutCellMinimum(cell);
            float spacing=bounds.w;
            float ready=GI_FixedWorldCellReadyFraction(region,cell,bounds,samplePos);
            if(ready>bestReady){partialCell=cell;bestReady=ready;}
            if(ready>=1.0-1e-6)
            {
                if(spacing+1e-6<desired)belowCell=cell;
                else if(fineSpacing<=0.0)
                {
                    fineCell=cell;fineSpacing=spacing;
                    // 当前完整层已使原混合权重为零；所有消费者均不读取粗层。
                    // 停止祖先就绪查询，避免再构造一个不会消费的 stencil。
                    coarseWeight=smoothstep(0.0,1.0,clamp(level-log2(fineSpacing/minimum),0.0,1.0));
                    if(coarseWeight<=0.0)break;
                }
                else if(spacing>fineSpacing*1.001)
                {
                    if(spacing<=fineSpacing*2.001)
                    {
                        coarseCell=cell;
                    }
                    break;
                }
            }
        }
        if(node==GI_INVALID_ADDRESS)break;
        uvec2 lighting=GI_LayoutNodeLighting(node);
#if defined(GI_RECEIVER_VISIBILITY) || defined(GI_RECEIVER_VISIBILITY_PREPARE)
        if(lighting.y==GI_INVALID_ADDRESS)neighborCell=GI_LayoutNodeNeighborCell(node);
#endif
        cell=lighting.x==GI_INVALID_ADDRESS?GI_INVALID_ADDRESS:GI_PARENT_CELL_BIT|lighting.x;
        node=lighting.y;
    }
    if(fineSpacing<=0.0)fineCell=belowCell!=GI_INVALID_ADDRESS?belowCell:partialCell;
    if(coarseCell==GI_INVALID_ADDRESS)coarseWeight=0.0;
    bool neighbor=false;
#if defined(GI_RECEIVER_VISIBILITY) || defined(GI_RECEIVER_VISIBILITY_PREPARE)
    if(bestReady<0.0 && neighborCell!=GI_INVALID_ADDRESS)
    {fineCell=neighborCell;neighbor=true;}
#endif
    GIProbeCandidates empty=GI_EmptyProbeCandidates(samplePos);
    GIProbeCandidates fine=fineCell==GI_INVALID_ADDRESS?empty:GI_GatherCellCandidates(region,fineCell,samplePos);
    GIProbeCandidates coarse=coarseCell==GI_INVALID_ADDRESS?empty:GI_GatherCellCandidates(region,coarseCell,samplePos);
    fine.neighbor=neighbor;
    return GIProbeCandidateLayers(fine,coarse,coarseWeight);
}
#endif
GIProbeCandidates GI_GatherProbeCandidates(uint region, ivec3 counts,
    vec3 worldPos, vec3 N, vec3 volumeMin, vec3 volumeSize, float normalBias)
{
#ifdef GI_RECEIVER_NORMAL_BIAS
    normalBias=GI_RECEIVER_NORMAL_BIAS(region,normalBias);
#endif
    GIProbeCandidates result = GI_EmptyProbeCandidates(worldPos);
#ifdef GI_PROBE_LAYOUT_DATA_GLSL
    if (GI_LayoutRegionIsSparse(region))
    {
        if(GI_LayoutIsFixedWorld())return GI_GatherFixedWorldCandidateLayers(region,worldPos,N,normalBias).fine;
        vec3 samplePos;
        uint node = GI_LayoutLocateSampleNode(region, worldPos, N, normalBias, samplePos);
        result.samplePosition = samplePos;
        if (node == GI_INVALID_ADDRESS) return result;
        uint leaf = GI_LayoutNodeLeaf(node);
        if (leaf != GI_INVALID_ADDRESS)
        {
            result = GI_GatherCellCandidates(region, leaf, samplePos);
            if (GI_HasCandidateAddresses(result))return result;
        }
        // 空间 miss 或缺页读取父层；每次返回同一层最多八个真实来源，不累加父子光照。
        uint maximumDepth = min(GI_LayoutRegionWord(region, 3u).x, 24u);
        for (uint depth = 0u; node != GI_INVALID_ADDRESS && depth <= maximumDepth; ++depth)
        {
            uvec2 lighting = GI_LayoutNodeLighting(node);
            if (lighting.x != GI_INVALID_ADDRESS)
            {
                GIProbeCandidates parent = GI_GatherCellCandidates(region, GI_PARENT_CELL_BIT | lighting.x, samplePos);
                for (uint i = 0u; i < 8u; ++i)
                {
                    if (parent.probes[i] == GI_INVALID_ADDRESS || parent.weights[i] <= 0.0) continue;
                    GIProbeState state = GI_LOAD_PROBE_STATE_AT_ADDRESS(region,parent.probes[i]);
                    if (state.metadata.x == 1u) return parent;
                }
            }
            node = lighting.y;
        }
        return GI_EmptyProbeCandidates(samplePos);
    }
    GI_LayoutQueryBounds(region, counts, volumeMin, volumeSize);
#endif
    vec3 spacing = volumeSize / vec3(counts);
    result.samplePosition = clamp(worldPos + N * max(normalBias, 0.0),
        volumeMin + spacing * 0.5, volumeMin + volumeSize - spacing * 0.5);
    vec3 coordinate = (result.samplePosition - volumeMin) / spacing - 0.5;
    ivec3 base = ivec3(floor(coordinate));
    vec3 fraction = clamp(coordinate - floor(coordinate), vec3(0.0), vec3(1.0));
    for (uint i = 0u; i < 8u; ++i)
    {
        ivec3 corner = ivec3(i & 1u, (i >> 1u) & 1u, i >> 2u);
        ivec3 tap = clamp(base + corner, ivec3(0), counts - 1);
        vec3 blend = mix(1.0 - fraction, fraction, vec3(corner));
        result.probes[i] = GI_ProbeAtlasLinearIndex(tap, counts);
#ifdef GI_PROBE_LAYOUT_DATA_GLSL
        result.probes[i] = GI_LayoutRegularAddress(region, tap, counts);
#endif
        result.weights[i] = blend.x * blend.y * blend.z;
    }
    return result;
}
GIProbeCandidateLayers GI_GatherProbeCandidateLayers(uint region,ivec3 counts,vec3 worldPos,vec3 normal,
    vec3 minimum,vec3 size,float normalBias)
{
#ifdef GI_PROBE_LAYOUT_DATA_GLSL
    if(GI_LayoutIsFixedWorld())
    {
#ifdef GI_RECEIVER_NORMAL_BIAS
        normalBias=GI_RECEIVER_NORMAL_BIAS(region,normalBias);
#endif
        return GI_GatherFixedWorldCandidateLayers(region,worldPos,normal,normalBias);
    }
#endif
    return GIProbeCandidateLayers(GI_GatherProbeCandidates(region,counts,worldPos,normal,minimum,size,normalBias),
        GI_EmptyProbeCandidates(worldPos),0.0);
}
#endif
