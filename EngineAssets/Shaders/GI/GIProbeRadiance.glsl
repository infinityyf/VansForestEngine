#ifndef GI_PROBE_RADIANCE_GLSL
#define GI_PROBE_RADIANCE_GLSL
// A finite miss is transport from its endpoint, not proof of an unobstructed sky.
// All level reads precede this frame's atlas writes. Missing cache entries supply
// a conservative zero lower bound; their weights are never discarded.
vec4 GI_SampleFiniteMissCandidates(uint selected,GIProbeCandidates candidates,vec3 endpoint,vec3 incomingDirection)
{
    vec4 value=vec4(0);
    ivec3 size=textureSize(giRadianceAtlas[nonuniformEXT(selected)],0);
    ivec2 grid=size.xy/GI_RADIANCE_OCTA_RES;uint capacity=uint(grid.x*grid.y);
    float total=0;
    ivec3 candidateCounts=ivec3(GI_LayoutRegionWord(selected,2u).xyz);
    vec3 candidateMinimum=GI_LayoutRegionMin(selected).xyz,candidateSize=GI_LayoutRegionSize(selected).xyz;
    if(candidates.sourceCell==GI_INVALID_ADDRESS)
        GI_LayoutQueryBounds(selected,candidateCounts,candidateMinimum,candidateSize);
    for(uint i=0u;i<8u;++i)
    {
        uint probe=candidates.probes[i];float weight=candidates.weights[i];
        if(probe==GI_INVALID_ADDRESS || weight<=0.0)continue;
#ifdef GI_REQUEST_TRANSPORT_PROBE
        GI_REQUEST_TRANSPORT_PROBE(selected,probe);
#endif
        uint physical=GI_AtlasPhysicalProbe(selected,probe);
        if(physical==GI_INVALID_ADDRESS){total+=weight;continue;}
        GIProbeState state=GI_LOAD_PROBE_STATE_AT_ADDRESS(selected,GI_ProbeStateAddressFromAtlas(probe,physical));
        // Unpublished samples are unknown and retain their conservative zero
        // weight. Published probes excluded by geometry provide no support;
        // treating them as black would darken free space around solid walls.
        if(state.metadata.x!=1u || (GI_LayoutIsFixedWorld() && state.metadata.w!=GI_ProbeSlotGenerationAtPhysical(physical)))
        {total+=weight;continue;}
        if(!GI_ProbeContributes(state))continue;
        ivec2 tile=GI_AtlasTileIndex(physical%capacity,grid.x);int layer=int(physical/capacity);
        vec4 geometry=GI_CandidatePositionAndRange(selected,probe,candidates.sourceCell,
            candidateCounts,candidateMinimum,candidateSize);
        vec3 delta=endpoint-(geometry.xyz+state.traceOffsetAndBackface.xyz);
        float distance=length(delta);
        vec3 direction=distance>1e-6?delta/distance:incomingDirection;
        float visibility=GI_EvaluateProbeVisibilityTile(giVisibilityAtlas[nonuniformEXT(selected)],tile,layer,
            direction,distance/max(geometry.w,1e-6),1.0/vec2(grid*GI_VISIBILITY_OCTA_RES));
        weight*=visibility;total+=weight;
        vec2 texel=GI_OctahedralEncode(incomingDirection)*float(GI_RADIANCE_INTERIOR_RES)+1.0;
        value+=textureLod(giRadianceAtlas[nonuniformEXT(selected)],
            vec3(GI_AtlasUVFromTileIndex(tile,texel,GI_RADIANCE_OCTA_RES,1.0/vec2(size.xy)),float(layer)),0.0)*weight;
    }
    if(total>0.0)value/=total;
    return value;
}
bool GI_SampleFiniteMissRadiance(vec3 endpoint,vec3 incomingDirection,out vec4 value)
{
    value=vec4(0);uint selected=GI_INVALID_ADDRESS;float finest=3.402823e38;
    for(uint region=0u;region<GI_LayoutRegionCount();++region)
    {
        vec4 minimum=GI_LayoutRegionMin(region);vec3 size=GI_LayoutRegionSize(region).xyz;
        if(GI_IsInsideVolume(endpoint,minimum.xyz,size) && minimum.w<finest)
        {selected=region;finest=minimum.w;}
    }
    if(selected==GI_INVALID_ADDRESS)return false;
    GIProbeCandidateLayers layers=GI_GatherProbeCandidateLayers(selected,
        ivec3(GI_LayoutRegionWord(selected,2u).xyz),endpoint,vec3(0),GI_LayoutRegionMin(selected).xyz,
        GI_LayoutRegionSize(selected).xyz,0.0);
    value=GI_SampleFiniteMissCandidates(selected,layers.fine,endpoint,incomingDirection);
    if(layers.coarseWeight>0.0)value=mix(value,
        GI_SampleFiniteMissCandidates(selected,layers.coarse,endpoint,incomingDirection),layers.coarseWeight);
    return true;
}
#endif
