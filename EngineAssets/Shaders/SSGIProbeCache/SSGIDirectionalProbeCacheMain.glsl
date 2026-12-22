#include "../Common/CameraData.glsl"
#include "../GI/GIRegionCapacity.h"
#include "../GI/GIReceiverOrigin.glsl"
#include "../SkyLighting/SkyLighting.glsl"
#include "../SSGI/SSGIDirectionalSampling.glsl"
#include "../SSGI/SSGIDirectionalCoverage.glsl"
#include "../SSGI/SSGILightingConfidence.glsl"
#include "../SSGI/SSGIDirectionalStats.glsl"
#ifdef SSGI_PARTITIONED
#include "../SSGI/SSGIAngularPartition.glsl"
layout(local_size_x=32,local_size_y=1,local_size_z=1) in;
layout(set=1,binding=37,rgba16f) coherent uniform image2DArray outputPartition;
layout(set=1,binding=38,r32ui) writeonly uniform uimage2DArray outputLeaves;
layout(set=1,binding=5,r32f) writeonly uniform image2DArray outputGuide;
bool SSGI_TraceNearSurface(vec3 origin, vec3 direction, float angularFootprint, out vec3 radiance);
shared uint partitionLeaves[32];
shared float partitionScores[16];
shared float guideLighting[16];
shared vec4 receiverLobes[16];
shared ivec2 historyTaps[4];
shared uint historyTapMask;
shared uint partitionRefinedRoots;
#else
layout(local_size_x=64,local_size_y=1,local_size_z=1) in;
#endif
layout(set=1,binding=0) uniform sampler2D inputNormal;
layout(set=1,binding=1) uniform sampler2D inputDepth;
layout(set=1,binding=2) uniform sampler2D inputPosition;
layout(set=1,binding=3) uniform sampler2D inputMaterial;
layout(set=1,binding=4) uniform samplerCube inputSkyRadiance;
#ifndef SSGI_PARTITIONED
layout(set=1,binding=5,rgba16f) writeonly uniform image2DArray outputRadiance;
#endif
layout(set=1,binding=6,rgba16f) writeonly uniform image2D outputSurface;
#include "../GI/GIConsumerParameters.glsl"
layout(set=1,binding=7) uniform DirectionalInfo { GI_CONSUMER_PARAMETER_FIELDS };
layout(set=1,binding=9) uniform sampler2DArray giVisibilityAtlas[GI_MAX_REGION_COUNT];
#include "../GI/GIProbeStateData.glsl"
layout(set=1,binding=10,std430) readonly buffer ProbeStates { GIProbeState states[]; } probeStates[GI_MAX_REGION_COUNT];
layout(set=1,binding=18) uniform sampler2D inputColor;
layout(set=1,binding=19) uniform sampler2D hizDepth;
layout(set=1,binding=21) uniform sampler2D inputHistorySurface;
layout(set=1,binding=22) uniform sampler2D inputMotionVector;
layout(set=1,binding=32,r32ui) writeonly uniform uimage2D outputIdentity;
layout(set=1,binding=33) uniform usampler2D previousIdentity;
layout(set=1,binding=34) uniform sampler2DArray previousRadiance;
#define SSGI_HISTORY_BINDING 23
#include "../SSGI/SSGIHistory.glsl"
#define GI_LAYOUT_SET 1
#define GI_LAYOUT_BINDING 20
#include "../GI/GIProbeLayoutData.glsl"
GIProbeState LoadDirectionalProbeState(uint region,uint address)
{
    return address==GI_INVALID_ADDRESS?GIProbeState(vec4(0),vec4(0),uvec4(0)):probeStates[nonuniformEXT(region)].states[address];
}
#define GI_LOAD_PROBE_STATE_AT_ADDRESS(region,probe) LoadDirectionalProbeState(region,probe)
#define GI_RECEIVER_BINDING 24
#define GI_RECEIVER_BIAS_BINDING 30
#include "../GIReceiverBias/GIReceiverBiasCommon.glsl"
#include "../GI/GIReceiverVisibilityRead.glsl"
#include "../SSGI/SSGIDirectionalWorld.glsl"
shared SSGIDirectionalWorldStencil worldStencil,worldStencilBack;
shared vec4 anchorPosition,anchorGeometry;
shared float backScreenBias;
shared bool validAnchor,historySurfaceValid,historySourceValid;
shared ivec2 previousCacheCoord;
shared uvec4 laneCounts[64];
shared uint laneColorReject[64];

bool TraceReliableScreen(vec3 start,vec3 direction,ivec2 fullSize,out vec3 radiance,out bool rejected)
{
    rejected=false;radiance=vec3(0);
    float maximum=min(regionInfo.y,FarPlane);
    HiZTraceResult trace=TraceHiZ_UV_BoundedHierarchy(hizDepth,ViewMatrix,ProjectionMatrix,start,direction,
        maximum,0.0,0.02,128,max(0.0001,2.3841858e-7*float(max(fullSize.x,fullSize.y))),10);
    if(!trace.hit)return false;
    if(historyFrameParams.x<0.5){rejected=true;return false;}
    ivec2 pixel=clamp(ivec2(trace.uv*vec2(fullSize)),ivec2(0),fullSize-1);
    vec4 position=texelFetch(inputPosition,pixel,0);
    vec3 normal=normalize(texelFetch(inputNormal,pixel,0).xyz);
    float footprint;vec3 geometry=SSGI_DirectionalGeometricNormal(inputPosition,inputNormal,pixel,fullSize,position,normal,footprint);
    if(dot(geometry,-direction)<=0.0)return false;
    vec2 uv=(vec2(pixel)+0.5)/vec2(fullSize)-texelFetch(inputMotionVector,pixel,0).xy+historyFrameParams.yz;
    if(position.w<=0.0 || (LastVPMatrix*vec4(position.xyz,1)).w<=0.0 ||
        any(lessThan(uv,vec2(0))) || any(greaterThanEqual(uv,vec2(1)))){rejected=true;return false;}
    ivec2 previous=ivec2(floor(uv*vec2(fullSize)));
    if(!SSGI_HistorySurfaceMatches(texelFetch(inputHistorySurface,previous,0),position,geometry,normal,
        texelFetch(inputMaterial,pixel,0).z,footprint)){rejected=true;return false;}
    radiance=max(texelFetch(inputColor,previous,0).rgb,vec3(0));
    if(any(isnan(radiance)) || any(isinf(radiance))){rejected=true;return false;}
    return true;
}

#ifdef SSGI_PARTITIONED
void CollectReprojectedGuide(vec2 previousPixel,ivec2 fullSize,vec4 position,
    vec3 geometry,vec3 shading,float material,float footprint,uint sourceIdentity)
{
    // Confirm the reprojected receiver before looking for a coarser history anchor.
    ivec2 pixel=clamp(ivec2(floor(previousPixel+0.5)),ivec2(0),fullSize-1);
    if((LastVPMatrix*vec4(position.xyz,1)).w<=0.0 ||
        !SSGI_HistorySurfaceMatches(texelFetch(inputHistorySurface,pixel,0),position,geometry,shading,material,footprint))
        return;

    const int tile=int(SSGI_DIRECTIONAL_TILE_SIZE);
    ivec2 first=ivec2(floor((previousPixel-float(tile)*0.5)/float(tile)));
    ivec2 maximum=textureSize(previousIdentity,0)-1;
    for(int y=0;y<2;++y)
    for(int x=0;x<2;++x)
    {
        ivec2 candidate=clamp(first+ivec2(x,y),ivec2(0),maximum);
        ivec2 anchor=min(candidate*tile+ivec2(tile/2),fullSize-1);
        vec4 surface=texelFetch(inputHistorySurface,anchor,0);
        if(!SSGI_HistorySurfaceMatches(surface,position,geometry,shading,material,footprint*float(tile)))continue;
        float relativeDepth=dot(surface.xyz-position.xyz,geometry)/position.w;
        if(exp2(-10000.0*relativeDepth*relativeDepth)<=0.1)continue;
        historySurfaceValid=true;
        if(texelFetch(previousIdentity,candidate,0).r!=sourceIdentity)continue;
        uint tap=uint(y*2+x);
        historyTaps[tap]=candidate;
        historyTapMask|=1u<<tap;
    }
}

float GatherGuideLuminance(ivec2 cache,uint root)
{
    uint before=partitionRefinedRoots&((1u<<root)-1u);
    uint first=root+3u*uint(bitCount(before));
    bool refined=(partitionRefinedRoots&(1u<<root))!=0u;
    vec3 sum=vec3(0);
    uint count=refined?4u:1u;
    for(uint child=0u;child<count;++child)
    {
        vec4 sampleValue=imageLoad(outputPartition,ivec3(cache,int(first+child)));
        if(abs(sampleValue.a)<0.5 || any(isnan(sampleValue.rgb)) || any(isinf(sampleValue.rgb)))
            return -1.0;
        sum+=max(sampleValue.rgb,vec3(0));
    }
    return dot(sum/float(count),vec3(0.2126,0.7152,0.0722));
}

vec4 GatherReceiverLobe(uint sampleIndex,ivec2 anchor,ivec2 fullSize)
{
    ivec2 tap=ivec2(sampleIndex%4u,sampleIndex/4u);
    bool center=all(equal(tap,ivec2(2)));
    ivec2 offset=center?ivec2(0):(tap*2-3)*int(SSGI_DIRECTIONAL_TILE_SIZE/4u);
    ivec2 pixel=clamp(anchor+offset,ivec2(0),fullSize-1);
    vec4 position=texelFetch(inputPosition,pixel,0);
    vec4 shading=texelFetch(inputNormal,pixel,0);
    if(position.w<=0.0 || position.w>=FarPlane || dot(shading.xyz,shading.xyz)<=1e-8)return vec4(0);
    vec3 normal=normalize(shading.xyz);
    float relativeDepth=dot(anchorPosition.xyz-position.xyz,normal)/anchorPosition.w;
    if(!center && exp2(-10000.0*relativeDepth*relativeDepth)<=0.01)return vec4(0);
    bool spherical=VansIsThinFoliageMaterial(texelFetch(inputMaterial,pixel,0).z) && shading.w>0.0;
    return vec4(normal,spherical?2.0:1.0);
}

float ReceiverBRDF(vec3 direction)
{
    float sum=0.0,count=0.0;
    for(uint i=0u;i<16u;++i)
    {
        vec4 lobe=receiverLobes[i];
        if(lobe.w==0.0)continue;
        float cosine=dot(lobe.xyz,direction);
        sum+=lobe.w==2.0?0.28209479:SSGI_DiffuseGuideBRDF(cosine);
        count+=1.0;
    }
    return count>0.0?max(sum/count,0.0):0.28209479;
}
#endif

void main()
{
    uint lane=gl_LocalInvocationIndex;ivec2 cache=ivec2(gl_WorkGroupID.xy);
    ivec2 fullSize=max(ivec2(screenSize.xy),ivec2(1));
    ivec2 anchor=SSGI_UniformProbeAnchor(cache,fullSize);
#ifdef SSGI_PARALLEL_WORLD_STENCILS
    vec3 shading;
    float footprint, material;
    if(lane<2u)
    {
        vec4 position=texelFetch(inputPosition,anchor,0);
        bool valid=SSGI_UniformProbeSurfaceValid(position,texelFetch(inputDepth,anchor,0).r,FarPlane);
        footprint=0.0;
        shading=normalize(texelFetch(inputNormal,anchor,0).xyz);
        vec3 geometry=valid?SSGI_DirectionalGeometricNormal(inputPosition,inputNormal,anchor,fullSize,position,shading,footprint):vec3(0,1,0);
        float screenBias=0.0;
        if(valid)
        {
            material=texelFetch(inputMaterial,anchor,0).z;
            vec3 face=lane==0u?geometry:-geometry;
            GI_SetReceiverVisibility(anchor,position,face,round(material),footprint);
            SSGIDirectionalWorldStencil stencil=SSGI_BuildDirectionalWorldStencil(position.xyz,face);
            screenBias=GI_ReceiverScreenBias();
            if(lane==0u)worldStencil=stencil;
            else {worldStencilBack=stencil;backScreenBias=screenBias;}
        }
        if(lane==0u)
        {
            validAnchor=valid;
            anchorPosition=position;
            anchorGeometry=vec4(geometry,screenBias);
            if(preparedProbeSurface==0u)
                imageStore(outputSurface,cache,valid?vec4(geometry,position.w):vec4(0,1,0,FarPlane));
            if(!valid)imageStore(outputIdentity,cache,uvec4(0));
        }
    }
    barrier();
#else
    if(lane==0u)
    {
        anchorPosition=texelFetch(inputPosition,anchor,0);
        validAnchor=SSGI_UniformProbeSurfaceValid(anchorPosition,texelFetch(inputDepth,anchor,0).r,FarPlane);
        float footprint=0.0;vec3 shading=normalize(texelFetch(inputNormal,anchor,0).xyz);
        vec3 geometry=validAnchor?SSGI_DirectionalGeometricNormal(inputPosition,inputNormal,anchor,fullSize,anchorPosition,shading,footprint):vec3(0,1,0);
        anchorGeometry=vec4(geometry,footprint);
#ifdef SSGI_PARTITIONED
        if(preparedProbeSurface==0u)
#endif
            imageStore(outputSurface,cache,validAnchor?vec4(geometry,anchorPosition.w):vec4(0,1,0,FarPlane));
        historySurfaceValid=false;previousCacheCoord=cache;
#ifdef SSGI_PARTITIONED
        historyTapMask=0u;
#endif
        if(validAnchor)
        {
            vec2 uv=(vec2(anchor)+0.5)/vec2(fullSize)-texelFetch(inputMotionVector,anchor,0).xy+historyFrameParams.yz;
#ifndef SSGI_PARTITIONED
            if(historyFrameParams.x>=0.5 && all(greaterThanEqual(uv,vec2(0))) && all(lessThan(uv,vec2(1))))
            {
                ivec2 previous=ivec2(uv*vec2(fullSize));
                previousCacheCoord=clamp(ivec2(round((vec2(previous)-float(SSGI_DIRECTIONAL_TILE_SIZE/2u))/float(SSGI_DIRECTIONAL_TILE_SIZE))),ivec2(0),textureSize(previousIdentity,0)-1);
                ivec2 previousAnchor=min(previousCacheCoord*int(SSGI_DIRECTIONAL_TILE_SIZE)+ivec2(SSGI_DIRECTIONAL_TILE_SIZE/2u),fullSize-1);
                historySurfaceValid=SSGI_HistorySurfaceMatches(texelFetch(inputHistorySurface,previousAnchor,0),
                    anchorPosition,geometry,shading,texelFetch(inputMaterial,anchor,0).z,footprint);
            }
#endif
            GI_SetReceiverVisibility(anchor,anchorPosition,geometry,round(texelFetch(inputMaterial,anchor,0).z),footprint);
            worldStencil=SSGI_BuildDirectionalWorldStencil(anchorPosition.xyz,geometry);
            // 偏移只沿既有接收点安全偏移；不靠增大 TMin 隐藏近场。
            anchorGeometry.w=GI_ReceiverScreenBias();
            GI_SetReceiverVisibility(anchor,anchorPosition,-geometry,round(texelFetch(inputMaterial,anchor,0).z),footprint);
            worldStencilBack=SSGI_BuildDirectionalWorldStencil(anchorPosition.xyz,-geometry);
            backScreenBias=GI_ReceiverScreenBias();
            // 正反面分别建立偏移、距离矩和可见性支持；薄叶反向光照不能沿用正面 stencil。
            uint sourceIdentity=(((2166136261u^worldStencil.identity)*16777619u)^worldStencilBack.identity)*16777619u;
            imageStore(outputIdentity,cache,uvec4(sourceIdentity,0,0,0));
#ifdef SSGI_PARTITIONED
            if(historyFrameParams.x>=0.5 && all(greaterThanEqual(uv,vec2(0))) && all(lessThan(uv,vec2(1))))
                CollectReprojectedGuide(uv*vec2(fullSize)-0.5,fullSize,
                    anchorPosition,geometry,shading,texelFetch(inputMaterial,anchor,0).z,footprint,sourceIdentity);
            if(SSGI_LightingResponseAt(anchorPosition.xyz))historyTapMask=0u;
            historySourceValid=historyTapMask!=0u;
#else
            historySourceValid=historySurfaceValid && texelFetch(previousIdentity,previousCacheCoord,0).r==sourceIdentity;
#endif
#ifndef VANS_SHIPPING
            atomicAdd(directionalStatistics.anchors.x,1u);
            if(historySurfaceValid && !historySourceValid)atomicAdd(directionalStatistics.anchors.z,1u);
            if(!historySurfaceValid)atomicAdd(directionalStatistics.anchors.w,1u);
#endif
        }
        else imageStore(outputIdentity,cache,uvec4(0));
    }
    barrier();
#endif
    if(!validAnchor)
    {
#ifdef SSGI_PARTITIONED
        if(lane<16u)imageStore(outputGuide,ivec3(cache,int(lane)),vec4(-1,0,0,0));
        imageStore(outputPartition,ivec3(cache,int(lane)),vec4(0));
        imageStore(outputLeaves,ivec3(cache,int(lane)),uvec4(SSGI_PARTITION_INVALID));
#else
        imageStore(outputRadiance,ivec3(cache,int(lane)),vec4(0));
#endif
        return;
    }
#ifdef SSGI_PARTITIONED
#ifdef SSGI_PARALLEL_WORLD_STENCILS
    if(lane==0u)
    {
        historySurfaceValid=false;
        historyTapMask=0u;
        vec2 uv=(vec2(anchor)+0.5)/vec2(fullSize)-texelFetch(inputMotionVector,anchor,0).xy+historyFrameParams.yz;
        uint sourceIdentity=(((2166136261u^worldStencil.identity)*16777619u)^worldStencilBack.identity)*16777619u;
        imageStore(outputIdentity,cache,uvec4(sourceIdentity,0,0,0));
        if(historyFrameParams.x>=0.5 && all(greaterThanEqual(uv,vec2(0))) && all(lessThan(uv,vec2(1))))
            CollectReprojectedGuide(uv*vec2(fullSize)-0.5,fullSize,
                anchorPosition,anchorGeometry.xyz,shading,material,footprint,sourceIdentity);
        if(SSGI_LightingResponseAt(anchorPosition.xyz))historyTapMask=0u;
        historySourceValid=historyTapMask!=0u;
#ifndef VANS_SHIPPING
        atomicAdd(directionalStatistics.anchors.x,1u);
        if(historySurfaceValid && !historySourceValid)atomicAdd(directionalStatistics.anchors.z,1u);
        if(!historySurfaceValid)atomicAdd(directionalStatistics.anchors.w,1u);
#endif
    }
    else if(lane>=16u)receiverLobes[lane-16u]=GatherReceiverLobe(lane-16u,anchor,fullSize);
    barrier();
#endif
    if(lane<16u)
    {
        float sum=0.0,weight=0.0;
        for(uint tap=0u;tap<4u;++tap)
        {
            if((historyTapMask&(1u<<tap))==0u)continue;
            float luminance=texelFetch(previousRadiance,ivec3(historyTaps[tap],int(lane)),0).r;
            if(luminance<0.0)continue;
            sum+=luminance;weight+=1.0;
        }
        vec3 rootDirection=SSGI_PartitionDirectionMeasure(SSGI_PartitionPack(lane,vec2(0.5))).xyz;
        float lighting=sum/max(weight,1.0);
        if(weight<4.0)
        {
            vec4 world=dot(rootDirection,anchorGeometry.xyz)>=0.0?
                SSGI_SampleDirectionalWorld(worldStencil,rootDirection):SSGI_SampleDirectionalWorld(worldStencilBack,rootDirection);
            float unfilled=1.0-weight*0.25;
            lighting=world.a>0.0?lighting+dot(max(world.rgb,vec3(0)),vec3(0.2126,0.7152,0.0722))*unfilled:1.0;
        }
        guideLighting[lane]=lighting;
    }
#ifndef SSGI_PARALLEL_WORLD_STENCILS
    else receiverLobes[lane-16u]=GatherReceiverLobe(lane-16u,anchor,fullSize);
#endif
    barrier();
    if(lane<16u)
        partitionScores[lane]=ReceiverBRDF(SSGI_PartitionDirectionMeasure(SSGI_PartitionPack(lane,vec2(0.5))).xyz);
    barrier();
    if(lane==0u)
    {
        float sum=0.0;
        for(uint root=0u;root<16u;++root)sum+=guideLighting[root];
        float normalization=16.0/max(sum,0.0001);
        for(uint root=0u;root<16u;++root)
        {
            partitionScores[root]=SSGI_LumenImportanceScore(partitionScores[root],guideLighting[root]*normalization);
        }
        partitionRefinedRoots=SSGI_BuildAngularPartition(partitionScores,partitionLeaves);
    }
    barrier();
    if(lane==31u)
    {
        imageStore(outputLeaves,ivec3(cache,31),uvec4(SSGI_PARTITION_INVALID));
    }
    uint leaf=partitionLeaves[min(lane,30u)];
    uint packed=SSGI_PartitionPack(leaf,SSGI_PartitionJitter(SSGI_FRAME_SERIAL,
        uint(cache.y)*uint(imageSize(outputPartition).x)+uint(cache.x),leaf));
    vec3 direction=SSGI_PartitionDirectionMeasure(packed).xyz;
#else
    vec3 direction=SSGI_DirectionalDirection(lane);
#endif
#ifdef SSGI_PARTITIONED
    if(lane<31u)
#endif
    {
    bool frontFacing=dot(direction,anchorGeometry.xyz)>=0.0;
    vec3 start=anchorPosition.xyz+anchorGeometry.xyz*(frontFacing?anchorGeometry.w:-backScreenBias);
    vec3 radiance;bool rejected;
    bool screen=false;rejected=false;radiance=vec3(0);
#ifdef SSGI_PARTITIONED
    if(lane<31u)
#endif
        screen=TraceReliableScreen(start,direction,fullSize,radiance,rejected);
    float known=1.0;
#ifdef SSGI_PARTITIONED
    bool nearHit=false;
#endif
    if(!screen)
    {
        vec4 world=frontFacing?SSGI_SampleDirectionalWorld(worldStencil,direction):SSGI_SampleDirectionalWorld(worldStencilBack,direction);
        radiance=world.rgb;known=world.a;
#ifdef SSGI_PARTITIONED
        if(frontFacing && known<0.999)
        {
            vec3 nearRadiance;
            nearHit=SSGI_TraceNearSurface(start,direction,sqrt(SSGI_PartitionDirectionMeasure(packed).w),nearRadiance);
            if(nearHit)
            {
                radiance+=nearRadiance*(1.0-known);
                known=1.0;
            }
        }
#endif
    }
    float response=screen?0.0:(frontFacing?worldStencil.visibilityResponse:worldStencilBack.visibilityResponse);
#ifndef SSGI_PARTITIONED
    if(historySurfaceValid)
    {
        if(!historySourceValid && !screen)response=1.0;
        else
        {
            vec3 before=texelFetch(previousRadiance,ivec3(previousCacheCoord,int(lane)),0).rgb;
            response=max(response,SSGI_ContributionResponse(radiance,radiance-before));
        }
    }
#endif
    // The partition guide may change with spatial weights or residency. Its
    // identity mismatch alone is not a measured lighting change. Keep the
    // current visibility correction and the temporal pass lighting events.
    if(!SSGI_IsFinite(vec4(radiance,response)) || isnan(known) || isinf(known))
    {radiance=vec3(0);response=0.0;known=0.0;screen=false;}
    float signal=known>=0.999?SSGI_EncodeLightingSignal(screen?1.0:0.0,response,true):known*0.5;
    vec4 value=vec4(radiance,signal);
#ifdef SSGI_PARTITIONED
    if(lane<31u)
    {
        imageStore(outputPartition,ivec3(cache,int(lane)),value);
        imageStore(outputLeaves,ivec3(cache,int(lane)),uvec4(packed|(screen?1u<<27u:0u)|(known>=0.999?1u<<28u:0u)|(known>0.0?1u<<29u:0u)|(nearHit?1u<<30u:0u)));
    }
#else
    imageStore(outputRadiance,ivec3(cache,int(lane)),value);
#endif
    laneCounts[lane]=uvec4(1u,screen?1u:0u,screen?0u:1u,!screen && known<0.999?1u:0u);
    laneColorReject[lane] = rejected ? 1u : 0u;
#ifdef SSGI_PARTITIONED
    // A negative packed signal has a nonzero quantized response. Check the
    // RGB range before the half-float store can overflow a finite input.
    if (signal < 0.0 || any(greaterThan(abs(radiance), vec3(65504.0))))
        laneColorReject[lane] |= 2u;
#endif
    }
#ifdef SSGI_PARTITIONED
    // Reduce the stored half-float leaves. Packing a second copy can round differently.
    groupMemoryBarrier();
#endif
    barrier();
#ifdef SSGI_PARTITIONED
    if(lane<16u)imageStore(outputGuide,ivec3(cache,int(lane)),vec4(GatherGuideLuminance(cache,lane),0,0,0));
#endif
    if(lane==0u)
    {
#ifdef SSGI_PARTITIONED
        uvec4 counts = uvec4(0);
        uint rejects = 0u, flags = 0u;
#else
        uvec4 counts=uvec4(0);uint rejects=0u;
#endif
        for(uint i=0u;i<
#ifdef SSGI_PARTITIONED
            31u
#else
            SSGI_DIRECTIONAL_COUNT
#endif
            ; ++i)
        {
            counts += laneCounts[i];
#ifdef SSGI_PARTITIONED
            uint laneFlags = laneColorReject[i];
            rejects += laneFlags & 1u;
            flags |= laneFlags;
#else
            rejects += laneColorReject[i];
#endif
        }
#ifdef SSGI_PARTITIONED
        // Layer 31 has no directional leaf. Publish whether all real leaves
        // have unit availability and zero response alongside their payload.
        bool uniformSignal = counts.w == 0u && (flags & 2u) == 0u;
        imageStore(outputPartition, ivec3(cache, 31), vec4(uniformSignal ? 1.0 : 0.0, 0.0, 0.0, 0.0));
#endif
#ifndef VANS_SHIPPING
        atomicAdd(directionalStatistics.directions.x,counts.x);atomicAdd(directionalStatistics.directions.y,counts.y);
        atomicAdd(directionalStatistics.directions.z,counts.z);atomicAdd(directionalStatistics.directions.w,counts.w);
        atomicAdd(directionalStatistics.anchors.y,rejects);
        if(worldStencil.sky)atomicAdd(directionalStatistics.reconstruction.w,counts.z);
#endif
    }
}
