#ifndef SSGI_DIRECTIONAL_WORLD_GLSL
#define SSGI_DIRECTIONAL_WORLD_GLSL
#include "../GI/GIProbeCommon.glsl"
#include "../GI/GIProbeQueueTypes.glsl"
layout(set=1,binding=31) uniform sampler2DArray giRadianceAtlas[GI_MAX_REGION_COUNT];
layout(set=1,binding=36,std430) readonly buffer DirectionalWorldControls
{ GIProbeQueueControl controls[]; } directionalWorldControls[GI_MAX_REGION_COUNT];

struct SSGIDirectionalWorldStencil
{
    vec4 atlasAndWeight[16]; // xy 为 tile texel 原点，z 为数组层；寻址只在建 stencil 时解析。
    float known;
    float knownBlack;
    float visibilityResponse;
    uint identity;
    bool sky;
};

SSGIDirectionalWorldStencil SSGI_BuildDirectionalWorldStencil(vec3 receivingPosition,vec3 geometricNormal)
{
    SSGIDirectionalWorldStencil stencil;
    stencil.known=0.0;stencil.knownBlack=0.0;stencil.visibilityResponse=0.0;stencil.identity=2166136261u;stencil.sky=false;
    for(uint tap=0u;tap<16u;++tap)stencil.atlasAndWeight[tap]=vec4(0);
    if(GI_LayoutRegionCount()==0u || !GI_IsInsideVolume(receivingPosition,GI_LayoutRegionMin(0u).xyz,GI_LayoutRegionSize(0u).xyz))
    {stencil.sky=true;stencil.known=1.0;return stencil;}
    ivec3 candidateCounts=ivec3(GI_LayoutRegionWord(0u,2u).xyz);
    vec3 candidateMinimum=GI_LayoutRegionMin(0u).xyz,candidateSize=GI_LayoutRegionSize(0u).xyz;
    GIProbeCandidateLayers layers=GI_GatherProbeCandidateLayers(0u,candidateCounts,
        receivingPosition,geometricNormal,candidateMinimum,candidateSize,GI_LayoutRegionSize(0u).w);
    GI_LayoutQueryBounds(0u,candidateCounts,candidateMinimum,candidateSize);
    ivec2 tileGrid=textureSize(giRadianceAtlas[0],0).xy/GI_RADIANCE_OCTA_RES;
    uint pageCapacity=uint(tileGrid.x*tileGrid.y);
    for(uint layerIndex=0u;layerIndex<(layers.coarseWeight>0.0?2u:1u);++layerIndex)
    {
    GIProbeCandidates candidates=layers.fine;
    if(layerIndex==1u)candidates=layers.coarse;
    float layerWeight=layerIndex==0u?1.0-layers.coarseWeight:layers.coarseWeight;
    float total=0.0,spatial=0.0,known=0.0;
    for(uint tap=0u;tap<8u;++tap)
    {
        uint probe=candidates.probes[tap];float weight=candidates.weights[tap];
        if(probe==GI_INVALID_ADDRESS || weight<=0.0)continue;
        spatial+=weight;
        stencil.identity=(stencil.identity^probe)*16777619u;
        uint physical=GI_AtlasPhysicalProbe(0u,probe);
        if(physical==GI_INVALID_ADDRESS){total+=weight;continue;}
        GIProbeState state=GI_LOAD_PROBE_STATE_AT_ADDRESS(0u,GI_ProbeStateAddressFromAtlas(probe,physical));
        uint generation=GI_ProbeSlotGenerationAtPhysical(physical);
        stencil.identity=(stencil.identity^generation)*16777619u;
        stencil.identity=(stencil.identity^state.metadata.x)*16777619u;
        stencil.identity=(stencil.identity^directionalWorldControls[0].controls[physical].requests.w)*16777619u;
        for(uint axis=0u;axis<3u;++axis)stencil.identity=(stencil.identity^floatBitsToUint(state.traceOffsetAndBackface[axis]))*16777619u;
        if(state.metadata.x!=1u || state.metadata.w!=generation){total+=weight;continue;}
        if(!candidates.neighbor)known+=weight;
        if(!GI_ProbeContributes(state)){if(candidates.neighbor)total+=weight;continue;}
        vec4 geometry=GI_CandidatePositionAndRange(0u,probe,candidates.sourceCell,
            candidateCounts,candidateMinimum,candidateSize);
        vec3 delta=candidates.samplePosition-(geometry.xyz+state.traceOffsetAndBackface.xyz);
        float distance=length(delta);
        vec3 direction=distance>1e-6?delta/distance:geometricNormal;
        ivec2 tile=GI_AtlasTileIndex(physical%pageCapacity,tileGrid.x);int layer=int(physical/pageCapacity);
        float range=max(geometry.w,1e-6);
        if(candidates.neighbor && distance>range){total+=weight;continue;}
        float moments=GI_EvaluateProbeVisibilityTile(giVisibilityAtlas[0],tile,layer,direction,distance/range,
            1.0/vec2(tileGrid*GI_VISIBILITY_OCTA_RES));
        vec3 surfaceToProbe=geometry.xyz+state.traceOffsetAndBackface.xyz-receivingPosition;
        float facing=dot(surfaceToProbe,surfaceToProbe)>0.0?
            clamp(dot(normalize(surfaceToProbe),geometricNormal)*0.5+0.5,0.0,1.0):1.0;
        vec2 visible;
        if(candidates.neighbor)
        {
            if(!GI_ReceiverNeighborProbeVisibility(0u,probe,moments,facing*facing,visible))
            {total+=weight;continue;}
            known+=weight;
        }
        else visible=GI_ReceiverProbeVisibility(0u,probe,moments);
        stencil.visibilityResponse+=layerWeight*weight*abs(visible.x-visible.y);
        float support=facing*facing*visible.x;
        support=max(support,1e-6)*float(support>0.0);
        support*=min(1.0,support*support*25.0);
        weight*=support;total+=weight;
        stencil.atlasAndWeight[layerIndex*8u+tap]=vec4(vec2(tile*GI_RADIANCE_OCTA_RES),float(layer),weight);
    }
    stencil.known+=layerWeight*(spatial>0.0?known/spatial:0.0);
    if(total==0.0 && spatial>0.0 && known==spatial)stencil.knownBlack+=layerWeight;
    if(total>0.0)for(uint tap=0u;tap<8u;++tap)stencil.atlasAndWeight[layerIndex*8u+tap].w*=layerWeight/total;
    }
    return stencil;
}

// 返回接收点附近世界 probe 的方向 L；不读取 E/π，不叠加完整世界 GI。
vec4 SSGI_SampleDirectionalWorld(SSGIDirectionalWorldStencil stencil,vec3 direction)
{
    if(stencil.sky)return vec4(SampleSkyRadiance(inputSkyRadiance,direction),1.0);
    vec3 radiance=vec3(0.0);float coverage=0.0;
    vec2 inverseSize=1.0/vec2(textureSize(giRadianceAtlas[0],0).xy);
    vec2 texel=GI_OctahedralEncode(direction)*float(GI_RADIANCE_INTERIOR_RES)+float(GI_ATLAS_BORDER);
    for(uint tap=0u;tap<16u;++tap)
    {
        vec4 address=stencil.atlasAndWeight[tap];
        if(address.w<=0.0)continue;
        vec2 uv=(address.xy+texel)*inverseSize;
        vec4 value=textureLod(giRadianceAtlas[0],vec3(uv,address.z),0.0);
        radiance+=value.rgb*address.w;coverage+=value.a*address.w;
    }
    return vec4(max(radiance,vec3(0.0)),min(stencil.known,clamp(coverage+stencil.knownBlack,0.0,1.0)));
}
#endif
