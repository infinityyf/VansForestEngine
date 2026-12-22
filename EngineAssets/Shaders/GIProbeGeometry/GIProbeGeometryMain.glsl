#extension GL_EXT_nonuniform_qualifier : require
#include "../Common/Common.glsl"
#include "../GI/GIRegionCapacity.h"
#include "../GI/GIProbeStateData.glsl"
#include "../GI/GIProbeSamplingPolicy.h"
#define GI_WORK_SET 1
#define GI_WORK_BINDING 14
#define GI_WORK_ACCESS
#include "../GI/GIProbeWorkData.glsl"
#define GI_LAYOUT_SET 1
#define GI_LAYOUT_BINDING 15
#include "../GI/GIProbeLayoutData.glsl"
#define GI_GEOMETRY_CACHE_ACCESS
#include "../GI/GIProbeGeometryIdentity.glsl"
#include "../GI/GIProbeDispatch.glsl"
#ifdef GI_WORLD_ENABLED
#define GI_WORLD_SET 2
#include "../GIWorld/GIWorldScatterData.glsl"
#endif

struct GIProbeCachedHit { float distance, transmission; f16vec4 normal; };
struct GIProbeCachedMaterial { f16vec4 albedoRoughness, emission; };
// 三个 16 B 数据流分别满足设备的 storage-buffer 范围限制。
layout(set=1,binding=20,std430) buffer GeometryHits { GIProbeCachedHit values[]; } geometryHits;
layout(set=1,binding=21,std430) buffer GeometryMaterials { GIProbeCachedMaterial values[]; } geometryMaterials;
layout(set=1,binding=22,std430) buffer GeometryScattering { vec4 values[]; } geometryScattering;
// 全部区域共用一次帧级准入；缓存命中只占照明额度。
layout(set=1,binding=23,std430) buffer Admission
{
    uvec4 limits; // 主几何射线、照明 texel、probe 工作上限、保留
    uvec4 consumed; // 主几何射线、照明 texel、已准入工作、延后工作
} admission;
layout(set=1,binding=0,std430) buffer Distances { float values[]; } distances;
layout(set=1,binding=1,std430) buffer Normals { f16vec4 values[]; } normals;
layout(set=1,binding=2,std430) buffer Radiance { f16vec4 values[]; } radiance;
layout(set=1,binding=3,std430) buffer Emission { f16vec4 values[]; } emission;
layout(set=1,binding=10,std430) buffer Materials { f16vec4 values[]; } materials;
layout(set=1,binding=13,std430) readonly buffer States { GIProbeState values[]; } states[GI_MAX_REGION_COUNT];
layout(local_size_x=64) in;
shared uint reuseGeometry, incomplete, directionCount;

bool ReserveProbe()
{
    uint previous=atomicAdd(admission.consumed.z,0u);
    while(previous<admission.limits.z)
    {
        uint observed=atomicCompSwap(admission.consumed.z,previous,previous+1u);
        if(observed==previous)return true;
        previous=observed;
    }
    return false;
}

bool ReserveGeometry(uint count)
{
    uint previous=atomicAdd(admission.consumed.x,0u);
    while(count<=admission.limits.x && previous<=admission.limits.x-count)
    {
        uint observed=atomicCompSwap(admission.consumed.x,previous,previous+count);
        if(observed==previous)return true;
        previous=observed;
    }
    return false;
}

void main()
{
    uint activeIndex=gl_WorkGroupID.x+gl_WorkGroupID.y*gl_NumWorkGroups.x;
    if(activeIndex>=giProbeWork.header.x)return;
    uint lane=gl_LocalInvocationIndex,region=giProbeWork.header.z,rays=giProbeWork.header.y;
    uvec4 work=giProbeWork.entries[activeIndex].scheduling;
    uint physical=GI_AtlasPhysicalProbe(region,work.x);
    if(physical==0xffffffffu)return;
    GIProbeState state=states[nonuniformEXT(region)].values[GI_ProbeStateAddress(region,work.x)];
    if((work.w&GI_WORK_SUPPORT_VALIDATED)==0u && !GI_ProbeUpdateEligible(region,work.x,state.relocationAndConfidence.xyz))
    {
        if(lane==0u)giProbeWork.entries[activeIndex].scheduling.w|=GI_WORK_DEFERRED;
        return;
    }
    ivec3 counts=ivec3(giDispatch.dispatchParams.xyz);
    vec3 minimum=giDispatch.regionParams.xyz-vec3(counts)*giDispatch.gridParams.xyz*.5;
    vec3 basePosition=GI_LayoutProbePosition(region,work.x,counts,minimum,giDispatch.gridParams.xyz);
    uint scratch=GI_WorkRayOffset(activeIndex),cached=physical*GI_PROBE_REFRESH_RAYS;
    if(giDispatch.traceParams.w<.5)
    {
        if(lane==0u)
        {
            GIProbeGeometryIdentity previous=geometryIdentities.values[physical];
            // 几何与照明发布独立。GPU 队列已按实际缓存选择完整100/400方向，
            // 照明尚未发布时也可直接恢复已完成的400方向命中。
            bool startup=(work.w&GI_WORK_STARTUP)!=0u;
            directionCount=GI_WorkRayCount(activeIndex);
            rays=directionCount;
            work.w=(work.w&~GI_WORK_STARTUP)|(startup?GI_WORK_STARTUP:0u);
            // 角分辨率升级整体替换积分，不能把 100 个中心方向当成 400 集合的旧子集。
            if(previous.identity.w!=0u && previous.identity.y!=rays)work.w|=GI_WORK_RESET_GEOMETRY;
            // 命中缓存只依赖实际原点与完整方向；照明发布位置不参与几何复用资格。
            reuseGeometry=(work.w&GI_WORK_RESET_GEOMETRY)==0u &&
                previous.identity.w!=0u && previous.identity.xy==uvec2(work.x,rays) &&
                all(equal(previous.basePosition.xyz,basePosition)) &&
                all(equal(previous.traceOffset.xyz,state.relocationAndConfidence.xyz))?1u:0u;
            // CPU 只限制候选的照明暂存；实际几何费用由 GPU 的完整缓存身份决定。
            uint lighting=atomicAdd(admission.consumed.y,rays);
            bool accepted=lighting<=admission.limits.y && rays<=admission.limits.y-lighting;
            bool probeReserved=accepted && ReserveProbe();
            accepted=accepted && probeReserved;
            if(accepted && reuseGeometry==0u)accepted=ReserveGeometry(rays);
            if(!accepted)
            {
                atomicAdd(admission.consumed.y,0u-rays);
                if(probeReserved)atomicAdd(admission.consumed.z,0xffffffffu);
                atomicAdd(admission.consumed.w,1u);
                reuseGeometry=2u;
            }
            giProbeWork.entries[activeIndex].scheduling.w=(work.w&~(GI_WORK_REUSE_GEOMETRY|GI_WORK_DEFERRED))|
                (reuseGeometry==2u?GI_WORK_DEFERRED:reuseGeometry==1u?GI_WORK_REUSE_GEOMETRY:0u);
            if(reuseGeometry==0u)
            {
                uint span=activeIndex*giProbeWork.header.y+rays;
                atomicMax(giProbeWork.traceCommand.x,span);
                atomicMax(giProbeWork.worldCommand.x,(span+63u)/64u);
                atomicMax(giProbeWork.commitCommand.x,activeIndex+1u);
            }
        }
        barrier();
        if(reuseGeometry!=1u)return;
        if(lane==0u)giProbeWork.entries[activeIndex].emitters=geometryIdentities.values[physical].emitters;
        rays=directionCount;
        for(uint ray=lane;ray<rays;ray+=64u)
        {
            GIProbeCachedHit value=geometryHits.values[cached+ray];
            GIProbeCachedMaterial material=geometryMaterials.values[cached+ray];
            distances.values[scratch+ray]=value.distance;
            normals.values[scratch+ray]=value.normal;
            materials.values[scratch+ray]=material.albedoRoughness;
            emission.values[scratch+ray]=material.emission;
            radiance.values[scratch+ray]=f16vec4(0,0,0,value.transmission);
#ifdef GI_WORLD_ENABLED
            gwScatterEvents[scratch+ray]=geometryScattering.values[cached+ray];
#endif
        }
        return;
    }
    rays=GI_WorkRayCount(activeIndex);
    if((work.w&(GI_WORK_REUSE_GEOMETRY|GI_WORK_DEFERRED))!=0u)return;
    if(lane==0u)incomplete=0u;
    barrier();
    for(uint ray=lane;ray<rays;ray+=64u)
        if(distances.values[scratch+ray]<-1.5)atomicOr(incomplete,1u);
    barrier();
    // 部分球面或未知几何不能覆盖已有的完整缓存。
    if(incomplete!=0u)return;
    for(uint ray=lane;ray<rays;ray+=64u)
    {
        GIProbeCachedHit value;
        GIProbeCachedMaterial material;
        vec4 scattering;
        value.distance=distances.values[scratch+ray];value.normal=normals.values[scratch+ray];
        material.albedoRoughness=materials.values[scratch+ray];material.emission=emission.values[scratch+ray];
#ifdef GI_WORLD_ENABLED
        value.transmission=float(radiance.values[scratch+ray].w);
        scattering=gwScatterEvents[scratch+ray];
#else
        value.transmission=1.0;scattering=vec4(0,0,0,-1);
#endif
        geometryHits.values[cached+ray]=value;geometryMaterials.values[cached+ray]=material;
        geometryScattering.values[cached+ray]=scattering;
    }
    memoryBarrierBuffer();barrier();
    if(lane==0u)
    {
        geometryIdentities.values[physical].emitters=giProbeWork.entries[activeIndex].emitters;
        geometryIdentities.values[physical].basePosition=vec4(basePosition,0);
        geometryIdentities.values[physical].traceOffset=vec4(state.relocationAndConfidence.xyz,0);
        geometryIdentities.values[physical].identity=uvec4(work.x,rays,
            GI_ProbeOriginSeed(basePosition+state.relocationAndConfidence.xyz),giProbeWork.arena.z);
    }
}
