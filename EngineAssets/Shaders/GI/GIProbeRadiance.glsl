#ifndef GI_PROBE_RADIANCE_GLSL
#define GI_PROBE_RADIANCE_GLSL
// A finite miss is transport from its endpoint, not proof of an unobstructed sky.
// All level reads precede this frame's atlas writes. Missing cache entries supply
// a conservative zero lower bound; their weights are never discarded.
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
    GIProbeCandidates candidates=GI_GatherProbeCandidates(selected,
        ivec3(GI_LayoutRegionWord(selected,2u).xyz),endpoint,vec3(0),GI_LayoutRegionMin(selected).xyz,
        GI_LayoutRegionSize(selected).xyz,0.0);
    ivec3 size=textureSize(giRadianceAtlas[nonuniformEXT(selected)],0);
    ivec2 grid=size.xy/GI_RADIANCE_OCTA_RES;uint capacity=uint(grid.x*grid.y);
    float total=0;
    for(uint i=0u;i<8u;++i)
    {
        uint probe=candidates.probes[i];float weight=candidates.weights[i];
        if(probe==GI_INVALID_ADDRESS || weight<=0.0)continue;
        uint physical=GI_AtlasPhysicalProbe(selected,probe);
        GIProbeState state=GI_LOAD_PROBE_STATE(selected,probe);
        // Unpublished samples are unknown and retain their conservative zero
        // weight. Published probes excluded by geometry provide no support;
        // treating them as black would darken free space around solid walls.
        if(physical==GI_INVALID_ADDRESS || state.metadata.x!=1u)
        {total+=weight;continue;}
        if(!GI_ProbeContributes(state))continue;
        ivec2 tile=GI_AtlasTileIndex(physical%capacity,grid.x);int layer=int(physical/capacity);
        vec3 delta=endpoint-(candidates.positions[i]+state.traceOffsetAndBackface.xyz);
        float distance=length(delta);
        vec3 direction=distance>1e-6?delta/distance:incomingDirection;
        float visibility=GI_EvaluateProbeVisibilityTile(giVisibilityAtlas[nonuniformEXT(selected)],tile,layer,
            direction,distance/max(length(vec3(GI_LayoutPosition(selected,probe).w)),1e-6),1.0/vec2(grid*GI_VISIBILITY_OCTA_RES));
        weight*=visibility;total+=weight;
        vec2 texel=GI_OctahedralEncode(incomingDirection)*float(GI_RADIANCE_INTERIOR_RES)+1.0;
        value+=textureLod(giRadianceAtlas[nonuniformEXT(selected)],
            vec3(GI_AtlasUVFromTileIndex(tile,texel,GI_RADIANCE_OCTA_RES,1.0/vec2(size.xy)),float(layer)),0.0)*weight;
    }
    if(total>0.0)value/=total;
    return true;
}
#endif
