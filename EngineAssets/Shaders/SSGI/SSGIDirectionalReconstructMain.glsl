#extension GL_EXT_nonuniform_qualifier : require
#include "../Common/Common.glsl"
#include "../Common/CameraData.glsl"
#include "../GI/GIRegionCapacity.h"
#if !defined(SSGI_SPLIT_SCREEN)
#include "../SkyLighting/SkyLighting.glsl"
#endif
#include "SSGIDirectionalSampling.glsl"
#include "SSGIDirectionalCoverage.glsl"
#include "SSGILightingConfidence.glsl"
#include "SSGIDirectionalStats.glsl"
#if defined(SSGI_IRRADIANCE_WORLD_FALLBACK_ONLY) && (!defined(SSGI_PARTITIONED) || defined(SSGI_SPLIT_SCREEN) || defined(SSGI_SPLIT_WORLD))
#error Irradiance specialization requires direct partitioned reconstruction
#endif
#if defined(SSGI_SPLIT_SCREEN) && defined(SSGI_SPLIT_WORLD)
#error Split reconstruction stages are mutually exclusive
#endif
#if defined(SSGI_SPLIT_SCREEN) || defined(SSGI_SPLIT_WORLD)
#ifndef SSGI_PARTITIONED
#error Split reconstruction only supports the partitioned screen cache
#endif
#define SSGI_SPLIT_RECONSTRUCT 1
#include "SSGIReconstructSplitPolicy.h"
#ifdef SSGI_SPLIT_SCREEN
layout(set=1,binding=SSGI_SPLIT_RECONSTRUCT_MASK_BINDING,std430) writeonly buffer SplitFallbackMasks
#else
layout(set=1,binding=SSGI_SPLIT_RECONSTRUCT_MASK_BINDING,std430) readonly buffer SplitFallbackMasks
#endif
{ uvec4 values[]; } splitFallbackMasks;
#endif
#if defined(SSGI_PARTITIONED) && !defined(SSGI_SPLIT_WORLD)
#include "SSGIAngularPartition.glsl"
layout(set=1,binding=37) uniform sampler2DArray partitionRadiance;
layout(set=1,binding=38) uniform usampler2DArray partitionLeaves;
shared vec4 partitionX[32],partitionY[32],partitionZ[32],partitionArea[32];
#ifdef SSGI_HEMISPHERE_MOMENTS
shared vec4 partitionIntegrand[7][33];
#define partitionR partitionIntegrand[0]
#define partitionG partitionIntegrand[1]
#define partitionB partitionIntegrand[2]
#define partitionConfidence partitionIntegrand[4]
#define partitionResponse partitionIntegrand[5]
#define partitionAvailability partitionIntegrand[6]
#else
shared vec4 partitionR[32],partitionG[32],partitionB[32];
shared vec4 partitionConfidence[32],partitionResponse[32],partitionAvailability[32];
#endif
#endif
#ifdef SSGI_SPLIT_RECONSTRUCT
#define SSGI_RECONSTRUCT_GROUP_SIZE_X SSGI_SPLIT_RECONSTRUCT_GROUP_SIZE_X
#define SSGI_RECONSTRUCT_GROUP_SIZE_Y SSGI_SPLIT_RECONSTRUCT_GROUP_SIZE_Y
#elif defined(SSGI_PARTITIONED)
#define SSGI_RECONSTRUCT_GROUP_SIZE_X 16
#define SSGI_RECONSTRUCT_GROUP_SIZE_Y 8
#else
#define SSGI_RECONSTRUCT_GROUP_SIZE_X 8
#define SSGI_RECONSTRUCT_GROUP_SIZE_Y 8
#endif
layout(local_size_x=SSGI_RECONSTRUCT_GROUP_SIZE_X,local_size_y=SSGI_RECONSTRUCT_GROUP_SIZE_Y,local_size_z=1) in;
layout(set=1,binding=0) uniform sampler2D inputNormal;
layout(set=1,binding=3) uniform sampler2D inputPosition;
layout(set=1,binding=4) uniform samplerCube inputSkyRadiance;
layout(set=1,binding=5,rgba16f) writeonly uniform image2D resultR;
#include "../GI/GIConsumerParameters.glsl"
layout(set=1,binding=6) uniform DirectionalInfo { GI_CONSUMER_PARAMETER_FIELDS };
layout(set=1,binding=11) uniform sampler2D inputMaterial;
#ifndef SSGI_SPLIT_SCREEN
layout(set=1,binding=21) uniform sampler2DArray giVisibilityAtlas[GI_MAX_REGION_COUNT];
#include "../GI/GIProbeStateData.glsl"
layout(set=1,binding=22,std430) readonly buffer ProbeStates { GIProbeState states[]; } probeStates[GI_MAX_REGION_COUNT];
#endif
layout(set=1,binding=23) uniform sampler2DArray probeCacheRadiance;
layout(set=1,binding=24) uniform sampler2D probeCacheSurface;
#if defined(SSGI_PARTITIONED) && !defined(SSGI_SPLIT_RECONSTRUCT)
layout(set=1,binding=40) uniform sampler2D preparedWeights[2];
layout(push_constant) uniform UniformProbeCoverageControl { uint preparedWeightSlot; };
#endif
#define GI_LAYOUT_SET 1
#define GI_LAYOUT_BINDING 25
#include "../GI/GIProbeLayoutData.glsl"
#ifndef SSGI_SPLIT_SCREEN
GIProbeState LoadDirectionalProbeState(uint region,uint address)
{
    return address==GI_INVALID_ADDRESS?GIProbeState(vec4(0),vec4(0),uvec4(0)):probeStates[nonuniformEXT(region)].states[address];
}
#define GI_LOAD_PROBE_STATE_AT_ADDRESS(region,probe) LoadDirectionalProbeState(region,probe)
#define GI_RECEIVER_BINDING 26
#define GI_RECEIVER_BIAS_BINDING 27
#include "../GIReceiverBias/GIReceiverBiasCommon.glsl"
#include "../GI/GIReceiverVisibilityRead.glsl"
#ifdef SSGI_IRRADIANCE_WORLD_FALLBACK_ONLY
#include "../GI/GIProbeCommon.glsl"
#else
#include "SSGIDirectionalWorld.glsl"
#endif
#include "SSGIIrradianceFallback.glsl"
#endif
#ifndef SSGI_PARTITIONED
shared vec4 cacheDirections[256];
shared vec4 cacheLighting[256]; // xy 为已解码的置信度/响应，z 为可用比例；每组只解码一次。
#endif
#ifndef SSGI_SPLIT_WORLD
shared vec4 cachePositions[4],cacheSurfaces[4];
#endif
#ifndef SSGI_SPLIT_SCREEN
shared vec4 directionMeasure[64];
#endif
#ifdef VANS_SHIPPING
#define SSGI_PIXEL_COUNTS(value)
#else
#define SSGI_PIXEL_COUNTS(value) pixelCounts[lane]=value
shared uvec4 pixelCounts[SSGI_RECONSTRUCT_GROUP_SIZE_X*SSGI_RECONSTRUCT_GROUP_SIZE_Y];
#endif

#ifdef SSGI_HEMISPHERE_MOMENTS
#include "SSGIPartitionHemisphereMoments.glsl"
#endif

bool SSGI_CanUseWorldIrradiance(vec3 position)
{
#ifdef SSGI_IRRADIANCE_WORLD_FALLBACK_ONLY
    if(GI_LayoutRegionCount()==0u)return false;
#else
    if(!(directionalReconstruction.x>0.5) || GI_LayoutRegionCount()==0u)return false;
#endif
    vec3 minimum=GI_LayoutRegionMin(0u).xyz;
    return all(greaterThanEqual(position,minimum)) &&
        all(lessThanEqual(position,minimum+GI_LayoutRegionSize(0u).xyz));
}

void main()
{
    uint lane=gl_LocalInvocationIndex;
#ifdef SSGI_SPLIT_WORLD
    // 全组读取同一 mask；空组在任何 barrier 之前统一退出。
    uint groupIndex=gl_WorkGroupID.y*gl_NumWorkGroups.x+gl_WorkGroupID.x;
    uvec4 fallbackMask=splitFallbackMasks.values[groupIndex];
    if(all(equal(fallbackMask,uvec4(0))))return;
    bool fallbackLane=(fallbackMask[lane/SSGI_SPLIT_RECONSTRUCT_MASK_WORD_BITS]&
        (1u<<(lane%SSGI_SPLIT_RECONSTRUCT_MASK_WORD_BITS)))!=0u;
#endif
#ifndef SSGI_SPLIT_SCREEN
    if(lane<SSGI_DIRECTIONAL_COUNT)
        directionMeasure[lane]=vec4(SSGI_DirectionalDirection(lane),SSGI_DirectionalSolidAngle(lane));
#endif
    ivec2 pixel=ivec2(gl_GlobalInvocationID.xy),size=ivec2(screenSize.xy);
#ifndef SSGI_SPLIT_WORLD
    ivec2 cacheSize=textureSize(probeCacheSurface,0);
#endif
#ifdef SSGI_PARTITIONED
    // X 沿锚点间隔对齐，Y 保持原分组；左边界多发一组，只写入屏幕内像素。
    // 同一 16x8 像素块共用原来的 2x2 锚点和方向解码。
#ifdef SSGI_SPLIT_RECONSTRUCT
    pixel.x-=SSGI_SPLIT_RECONSTRUCT_PIXEL_SHIFT_X;
#else
    pixel.x-=SSGI_RECONSTRUCT_GROUP_SIZE_X/2;
#endif
#ifndef SSGI_SPLIT_WORLD
    ivec2 base=ivec2(int(gl_WorkGroupID.x)-1,
        int(floor((float(gl_WorkGroupID.y*uint(SSGI_RECONSTRUCT_GROUP_SIZE_Y))-float(SSGI_DIRECTIONAL_TILE_SIZE/2u))/float(SSGI_DIRECTIONAL_TILE_SIZE))));
#endif
#else
    // 完整 64 方向参考保持原 8x8 工作组与寻址。
    ivec2 base=ivec2(floor((vec2(gl_WorkGroupID.xy*uvec2(SSGI_RECONSTRUCT_GROUP_SIZE_X,SSGI_RECONSTRUCT_GROUP_SIZE_Y))-float(SSGI_DIRECTIONAL_TILE_SIZE/2u))/float(SSGI_DIRECTIONAL_TILE_SIZE)));
#endif
#ifndef SSGI_SPLIT_WORLD
#ifdef SSGI_HEMISPHERE_MOMENTS
    bool uniformSignal = true;
#endif
    for(uint tap=0u;tap<4u;++tap)
    {
        ivec2 cache=clamp(base+ivec2(tap&1u,tap>>1u),ivec2(0),cacheSize-1);
#ifdef SSGI_PARTITIONED
        if(lane<32u)
        {
            vec4 value=texelFetch(partitionRadiance,ivec3(cache,int(lane)),0);
#ifdef SSGI_HEMISPHERE_MOMENTS
            if (lane == 31u)
                uniformSignal = uniformSignal && value.x == 1.0;
#endif
            if(!SSGI_IsFinite(value))value=vec4(0);
            uint leaf=texelFetch(partitionLeaves,ivec3(cache,int(lane)),0).r;
            vec4 measure=leaf==SSGI_PARTITION_INVALID?vec4(0):SSGI_PartitionDirectionMeasure(leaf);
            vec2 signal=SSGI_DecodeLightingSignal(value.a,true);
            partitionX[lane][tap]=measure.x;partitionY[lane][tap]=measure.y;
            partitionZ[lane][tap]=measure.z;partitionArea[lane][tap]=measure.w;
            partitionR[lane][tap]=value.r;partitionG[lane][tap]=value.g;partitionB[lane][tap]=value.b;
            partitionConfidence[lane][tap]=signal.x;partitionResponse[lane][tap]=signal.y;
            partitionAvailability[lane][tap]=SSGI_DirectionalAvailability(value.a);
        }
#else
        vec4 value=texelFetch(probeCacheRadiance,ivec3(cache,int(lane)),0);
        if(!SSGI_IsFinite(value))value=vec4(0);
        cacheDirections[tap*SSGI_DIRECTIONAL_COUNT+lane]=value;
        cacheLighting[tap*SSGI_DIRECTIONAL_COUNT+lane]=vec4(SSGI_DecodeLightingSignal(value.a,true),
            SSGI_DirectionalAvailability(value.a),0.0);
#endif
        if(lane==tap)
        {
            ivec2 anchor=SSGI_UniformProbeAnchor(cache,size);
            cachePositions[tap]=texelFetch(inputPosition,anchor,0);cacheSurfaces[tap]=texelFetch(probeCacheSurface,cache,0);
        }
    }
#endif
#ifdef SSGI_HEMISPHERE_MOMENTS
    if (lane == 31u)
        hemisphereUniformSignal = uniformSignal;
    SSGI_PIXEL_COUNTS(uvec4(0));
    if (lane == 0u)
        hemisphereMixedDirections = 0u;
#else
    SSGI_PIXEL_COUNTS(uvec4(0));barrier();
#endif
    bool inside=all(greaterThanEqual(pixel,ivec2(0))) && all(lessThan(pixel,size));
#ifdef SSGI_SPLIT_WORLD
    // 非回退 lane 不读 GBuffer、不写 raw；仍参与两个统一 barrier。
    vec4 position=inside && fallbackLane?texelFetch(inputPosition,pixel,0):vec4(0);
#else
    vec4 position=inside?texelFetch(inputPosition,pixel,0):vec4(0);
#endif
    bool valid=inside && position.w>0.0 && position.w<FarPlane && SSGI_IsFinite(position);
    vec4 normalData=valid?texelFetch(inputNormal,pixel,0):vec4(0);
    float normalLengthSquared=dot(normalData.xyz,normalData.xyz);
    valid=valid && normalLengthSquared>1e-12 && SSGI_IsFinite(normalData) && !isinf(normalLengthSquared);
#ifdef SSGI_HEMISPHERE_MOMENTS
    vec3 normal = valid ? normalData.xyz * inversesqrt(normalLengthSquared) : vec3(0.0);
    hemisphereNormal[lane] = vec4(normal, valid ? 1.0 : 0.0);
    barrier();
    // The publisher guarantees complete support and no quantized response
    // for the group's four anchors. The branch is uniform across all lanes.
    if (hemisphereUniformSignal)
        SSGI_BuildHemisphereMoments(lane);
    if (valid)
    {
#else
    if(valid)
    {
        vec3 normal=normalData.xyz*inversesqrt(normalLengthSquared);
#endif
        float footprint=0.0;
        vec3 geometry=normal;
        float material=round(texelFetch(inputMaterial,pixel,0).z);
        float translucency=VansIsThinFoliageMaterial(material)?clamp(normalData.w,0.0,1.0)*0.7:0.0;
#if defined(SSGI_PARTITIONED) && !defined(SSGI_SPLIT_RECONSTRUCT)
        vec4 prepared=vec4(-1.0);
        if(preparedWeightSlot==1u)prepared=texelFetch(preparedWeights[0],pixel,0);
        if(preparedWeightSlot==2u)prepared=texelFetch(preparedWeights[1],pixel,0);
        bool usePrepared=prepared.x>=0.0;
#else
        const bool usePrepared=false;
#endif
        if(!usePrepared)
            geometry=SSGI_DirectionalGeometricNormal(inputPosition,inputNormal,pixel,size,position,normal,footprint);
#ifndef SSGI_SPLIT_WORLD
        float weights[4];
        float support=0.0;
#if defined(SSGI_PARTITIONED) && !defined(SSGI_SPLIT_RECONSTRUCT)
        if(usePrepared)
        {
            for(uint tap=0u;tap<4u;++tap)
            {
                weights[tap]=prepared[tap];
                support+=weights[tap];
            }
        }
        else
#endif
            support=SSGI_UniformProbeCoverage(pixel,position,geometry,FarPlane,cachePositions,cacheSurfaces,weights);
        bool fallback=!usePrepared && support<=SSGI_MIN_PROBE_SUPPORT;
#else
        bool fallback=true;
#endif
#ifdef SSGI_SPLIT_SCREEN
        if(fallback)
        {
            // 第一阶段先计有效/回退像素；unknown 与 E/pi 只由第二阶段累加。
            SSGI_PIXEL_COUNTS(uvec4(1u,0u,1u,0u));
        }
        else
        {
            for(uint tap=0u;tap<4u;++tap)weights[tap]/=support;
#else
        bool irradianceFallback=fallback && SSGI_CanUseWorldIrradiance(position.xyz);
        if(!irradianceFallback)
        {
#ifndef SSGI_IRRADIANCE_WORLD_FALLBACK_ONLY
        SSGIDirectionalWorldStencil stencil,backStencil;
        stencil.known=1.0;
        bool needsBack=translucency>0.0 || dot(normal,geometry)<0.9999;
        if(fallback)
        {
            GI_SetReceiverVisibility(pixel,position,geometry,material,footprint);
            stencil=SSGI_BuildDirectionalWorldStencil(position.xyz,geometry);
            if(needsBack)
            {
                GI_SetReceiverVisibility(pixel,position,-geometry,material,footprint);
                backStencil=SSGI_BuildDirectionalWorldStencil(position.xyz,-geometry);
            }
        }
#ifndef SSGI_SPLIT_WORLD
        else for(uint tap=0u;tap<4u;++tap)weights[tap]/=support;
#endif
#else
        // 当前模式的内部回退已走 E/pi；其余回退没有世界 stencil，只读取天空 L。
        if(!fallback)for(uint tap=0u;tap<4u;++tap)weights[tap]/=support;
#endif
#endif
        vec3 front=vec3(0),back=vec3(0);float frontMass=0.0,backMass=0.0,confidence=0.0,response=0.0;
        float availableFront=0.0,availableBack=0.0;
#if defined(SSGI_PARTITIONED) && !defined(SSGI_SPLIT_WORLD)
        if(!fallback)
        {
            // 每个锚点有独立分区；以本像素材质法线分别积分后作线性空间插值。
            vec4 frontR=vec4(0),frontG=vec4(0),frontB=vec4(0),backR=vec4(0),backG=vec4(0),backB=vec4(0);
            vec4 massFront=vec4(0),massBack=vec4(0),tapConfidence=vec4(0),tapResponse=vec4(0);
            vec4 tapAvailableFront=vec4(0),tapAvailableBack=vec4(0);
#ifdef SSGI_HEMISPHERE_MOMENTS
            if (translucency > 0.0 || !hemisphereUniformSignal)
            {
                for(uint direction=0u;direction<31u;++direction)
                {
                    vec4 cosine=normal.x*partitionX[direction]+normal.y*partitionY[direction]+normal.z*partitionZ[direction];
                    vec4 a=max(cosine,vec4(0))*partitionArea[direction];
                    if(translucency<=0.0 && !any(greaterThan(a,vec4(0))))continue;
                    frontR+=partitionR[direction]*a;frontG+=partitionG[direction]*a;frontB+=partitionB[direction]*a;
                    massFront+=a;tapConfidence+=partitionConfidence[direction]*a;
                    tapResponse+=partitionResponse[direction]*a;tapAvailableFront+=partitionAvailability[direction]*a;
                    if(translucency>0.0)
                    {
                        vec4 b=max(-cosine,vec4(0))*partitionArea[direction];
                        backR+=partitionR[direction]*b;backG+=partitionG[direction]*b;backB+=partitionB[direction]*b;
                        massBack+=b;tapAvailableBack+=partitionAvailability[direction]*b;
                    }
                }
            }
            else
            {
                frontR = SSGI_ReadHemisphereMoment(0u, normal);
                frontG = SSGI_ReadHemisphereMoment(1u, normal);
                frontB = SSGI_ReadHemisphereMoment(2u, normal);
                massFront = SSGI_ReadHemisphereMoment(3u, normal);
                tapConfidence = SSGI_ReadHemisphereMoment(4u, normal);
                uint mixed = hemisphereMixedDirections;
                while (mixed != 0u)
                {
                    uint direction = uint(findLSB(mixed));
                    mixed &= mixed - 1u;
                    vec4 cosine = normal.x * partitionX[direction] + normal.y * partitionY[direction] +
                        normal.z * partitionZ[direction];
                    vec4 a = max(cosine, vec4(0.0)) * hemisphereMixedMeasure[direction];
                    frontR += partitionR[direction] * a;
                    frontG += partitionG[direction] * a;
                    frontB += partitionB[direction] * a;
                    massFront += a;
                    tapConfidence += partitionConfidence[direction] * a;
                }
                tapAvailableFront = massFront;
            }
#else
            for(uint direction=0u;direction<31u;++direction)
            {
                vec4 cosine=normal.x*partitionX[direction]+normal.y*partitionY[direction]+normal.z*partitionZ[direction];
                vec4 a=max(cosine,vec4(0))*partitionArea[direction];
                if(translucency<=0.0 && !any(greaterThan(a,vec4(0))))continue;
                frontR+=partitionR[direction]*a;frontG+=partitionG[direction]*a;frontB+=partitionB[direction]*a;
                massFront+=a;tapConfidence+=partitionConfidence[direction]*a;
                tapResponse+=partitionResponse[direction]*a;tapAvailableFront+=partitionAvailability[direction]*a;
                if(translucency>0.0)
                {
                    vec4 b=max(-cosine,vec4(0))*partitionArea[direction];
                    backR+=partitionR[direction]*b;backG+=partitionG[direction]*b;backB+=partitionB[direction]*b;
                    massBack+=b;tapAvailableBack+=partitionAvailability[direction]*b;
                }
            }
#endif
            vec4 blend=vec4(weights[0],weights[1],weights[2],weights[3]);
            vec4 frontWeight=blend/max(massFront,vec4(1e-6)),backWeight=blend/max(massBack,vec4(1e-6));
            front=vec3(dot(frontR,frontWeight),dot(frontG,frontWeight),dot(frontB,frontWeight));
            back=vec3(dot(backR,backWeight),dot(backG,backWeight),dot(backB,backWeight));
            confidence=dot(tapConfidence,frontWeight);response=dot(tapResponse,frontWeight);
            availableFront=dot(tapAvailableFront,frontWeight);availableBack=dot(tapAvailableBack,backWeight);
            frontMass=1.0;backMass=1.0;
        }
#ifndef SSGI_SPLIT_SCREEN
        else
#endif
#endif
#ifndef SSGI_SPLIT_SCREEN
        {
        for(uint direction=0u;direction<SSGI_DIRECTIONAL_COUNT;++direction)
        {
            vec4 measure=directionMeasure[direction];vec3 omega=measure.xyz;
            float cosine=dot(normal,omega),angle=measure.w;
            float a=max(cosine,0.0)*angle,b=max(-cosine,0.0)*angle;
            // 完整方向场仍保留；只跳过对该像素材质积分恰为零的读取。
            if(a+translucency*b<=0.0)continue;
            vec3 radiance=vec3(0);vec2 signal=vec2(0);float known=1.0;
            if(fallback)
            {
#ifdef SSGI_IRRADIANCE_WORLD_FALLBACK_ONLY
                vec4 world=vec4(SampleSkyRadiance(inputSkyRadiance,omega),1.0);
#else
                vec4 world=needsBack && dot(omega,geometry)<0.0?
                    SSGI_SampleDirectionalWorld(backStencil,omega):SSGI_SampleDirectionalWorld(stencil,omega);
#endif
                if(!SSGI_IsFinite(world))world=vec4(0);
                radiance=world.rgb;known=world.a;
            }
            else
            {
#ifndef SSGI_PARTITIONED
                // 四锚点为固定访问；避免为每个像素、每个方向重复循环和整数解包。
                radiance=cacheDirections[direction].rgb*weights[0];
                radiance+=cacheDirections[64u+direction].rgb*weights[1];
                radiance+=cacheDirections[128u+direction].rgb*weights[2];
                radiance+=cacheDirections[192u+direction].rgb*weights[3];
                vec4 quality=cacheLighting[direction]*weights[0];
                quality+=cacheLighting[64u+direction]*weights[1];
                quality+=cacheLighting[128u+direction]*weights[2];
                quality+=cacheLighting[192u+direction]*weights[3];
                signal=quality.xy;known=quality.z;
#endif
            }
            front+=radiance*a;back+=radiance*b;frontMass+=a;backMass+=b;
            confidence+=signal.x*a;response+=signal.y*a;
            availableFront+=known*a;
            availableBack+=known*b;
        }
        }
#endif
        // 对常量 L 精确守恒；方向 L 始终先插值，再由每个像素自己的材质法线积分。
        front/=max(frontMass,1e-6);back/=max(backMass,1e-6);
        vec3 value=mix(front,max(front,back),translucency);
        confidence/=max(frontMass,1e-6);response/=max(frontMass,1e-6);
#ifndef SSGI_SPLIT_SCREEN
#ifdef SSGI_IRRADIANCE_WORLD_FALLBACK_ONLY
        if(fallback)response=0.0;
#else
        if(fallback)response=max(stencil.visibilityResponse,needsBack?backStencil.visibilityResponse:0.0);
#endif
#endif
        float frontCoverage=availableFront/max(frontMass,1e-6);
        float backCoverage=availableBack/max(backMass,1e-6);
        float availability=min(frontCoverage,mix(1.0,backCoverage,translucency));
        // Back-only thin foliage is usable provisionally. It cannot certify the missing front.
        if(frontCoverage<=0.0)
            availability=min(translucency*backCoverage,1.0/15.0);
        // Geometric agreement alone does not make a screen anchor's lighting readable.
        bool missingScreenLight=!fallback && availability<=0.0 && SSGI_CanUseWorldIrradiance(position.xyz);
        if(missingScreenLight)
        {
#ifdef SSGI_SPLIT_SCREEN
            SSGI_PIXEL_COUNTS(uvec4(1u,0u,1u,0u));
#else
            irradianceFallback=true;
#endif
        }
        else
        {
            imageStore(resultR,pixel,vec4(max(value,vec3(0)),SSGI_EncodeReconstructionSignal(confidence,response,availability)));
            SSGI_PIXEL_COUNTS(uvec4(1u,availability<0.999?1u:0u,fallback?1u:0u,0u));
        }
        }
#ifndef SSGI_SPLIT_SCREEN
        if(irradianceFallback)
        {
            if(usePrepared)
                geometry=SSGI_DirectionalGeometricNormal(inputPosition,inputNormal,pixel,size,position,normal,footprint);
            float response;
            vec4 value=SSGI_UnsupportedIrradiance(pixel,position,geometry,normal,material,footprint,translucency,response);
            if(!SSGI_IsFinite(vec4(value.rgb,response)) || isnan(value.a) || isinf(value.a))
            {value=vec4(0);response=0.0;}
            imageStore(resultR,pixel,vec4(value.rgb,SSGI_EncodeReconstructionSignal(0.0,response,value.a)));
            SSGI_PIXEL_COUNTS(uvec4(1u,value.a<0.999?1u:0u,1u,1u));
        }
#endif
    }
#ifndef SSGI_SPLIT_WORLD
    else if(inside)imageStore(resultR,pixel,vec4(0));
#endif
#ifndef VANS_SHIPPING
    barrier();
    if(lane==0u)
    {
        uvec4 counts=uvec4(0);
#ifdef SSGI_SPLIT_SCREEN
        uvec4 fallbackMask=uvec4(0);
#endif
        for(uint i=0u;i<uint(SSGI_RECONSTRUCT_GROUP_SIZE_X*SSGI_RECONSTRUCT_GROUP_SIZE_Y);++i)
        {
            counts+=pixelCounts[i];
#ifdef SSGI_SPLIT_SCREEN
            if(pixelCounts[i].z!=0u)fallbackMask[i/SSGI_SPLIT_RECONSTRUCT_MASK_WORD_BITS]|=
                1u<<(i%SSGI_SPLIT_RECONSTRUCT_MASK_WORD_BITS);
#endif
        }
#ifdef SSGI_SPLIT_SCREEN
        // 每组每帧覆盖完整128位，包括零 mask；无需清零或原子分配。
        uint groupIndex=gl_WorkGroupID.y*gl_NumWorkGroups.x+gl_WorkGroupID.x;
        splitFallbackMasks.values[groupIndex]=fallbackMask;
#endif
#ifndef SSGI_SPLIT_WORLD
        atomicAdd(directionalStatistics.reconstruction.x,counts.x);
#endif
        atomicAdd(directionalStatistics.reconstruction.y,counts.y);
#ifndef SSGI_SPLIT_WORLD
        atomicAdd(directionalStatistics.reconstruction.z,counts.z);
#endif
        atomicAdd(directionalStatistics.identity.w,counts.w);
    }
#endif
}
