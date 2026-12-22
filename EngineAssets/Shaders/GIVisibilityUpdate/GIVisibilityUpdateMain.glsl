#extension GL_GOOGLE_include_directive : require
#include "../Common/Common.glsl"
#include "../GI/GIProbeCommon.glsl"
#include "../GI/GIProbeUpdateCommon.glsl"
#include "../GI/GIProbeStateData.glsl"
#define GI_WORK_SET 0
#define GI_WORK_BINDING 5
#define GI_LAYOUT_SET 0
#define GI_LAYOUT_BINDING 6
#include "../GI/GIProbeLayoutData.glsl"
#include "../GI/GIProbeWorkData.glsl"
#include "../GI/GIEmitterSample.glsl"
#ifdef GI_WORLD_ENABLED
#define GI_WORLD_SET 0
#define GI_WORLD_SCATTER_BINDING 8
#include "../GIWorld/GIWorldScatterData.glsl"
#endif
layout(local_size_x=128) in;
layout(set=0,binding=0,std430) readonly buffer HitDistance { float values[]; } hitDistance;
layout(set=0,binding=1,rg32f) writeonly uniform image2DArray visibilityAtlas;
layout(set=0,binding=2,std430) readonly buffer Radiance { f16vec4 values[]; } radiance;
layout(set=0,binding=3,rgba16f) writeonly uniform image2DArray irradianceAtlas;
layout(set=0,binding=4,std430) readonly buffer State { GIProbeState values[]; } states;
layout(set=0,binding=7,rgba16f) writeonly uniform image2DArray radianceAtlas;
#include "../GI/GIProbeDispatch.glsl"
#include "../GI/GIProbeSkyTrace.glsl"
shared vec4 directionDistance[128];
shared vec4 incomingRadiance[128];
shared vec2 solidAngleCoverage[128];
shared vec4 radianceTile[100];
shared vec4 irradianceTile[25];
shared vec2 distanceTile[100];
#ifdef GI_WORLD_ENABLED
shared uint incomplete;
#endif
// Octahedral edges join the reversed adjacent edge, including the four corners.
ivec2 BorderSource(ivec2 p,int size)
{
    bool bx=p.x==0||p.x==size-1,by=p.y==0||p.y==size-1;
    ivec2 q=clamp(p,ivec2(1),ivec2(size-2));
    if(bx&&by)return ivec2(size-1)-q;
    if(bx)q.y=size-1-q.y;
    if(by)q.x=size-1-q.x;
    return q;
}
vec3 Direction(uint lane,uint interior)
{return GI_OctahedralDecode((vec2(lane%interior,lane/interior)+.5)/float(interior));}
ivec3 AtlasBase(uint physical,ivec3 size,int tile)
{
    uint columns=uint(size.x/tile),capacity=columns*uint(size.y/tile);
    uint local=physical%capacity;
    return ivec3(ivec2(local%columns,local/columns)*tile,int(physical/capacity));
}
void main()
{
    uint entry=gl_WorkGroupID.x+gl_WorkGroupID.y*gl_NumWorkGroups.x;
    if(entry>=giProbeWork.header.x)return;
    uvec4 work=giProbeWork.entries[entry].scheduling;
    if((work.w&GI_WORK_DEFERRED)!=0u)return;
    uint physical=GI_AtlasPhysicalProbe(giProbeWork.header.z,work.x);
    if(physical==GI_INVALID_ADDRESS)return;
    if((work.w&GI_WORK_SUPPORT_VALIDATED)==0u && !GI_ProbeUpdateEligible(giProbeWork.header.z,work.x,
        states.values[GI_ProbeStateAddress(giProbeWork.header.z,work.x)].relocationAndConfidence.xyz))return;
    uint lane=gl_LocalInvocationIndex,rays=GI_WorkRayCount(entry),offset=GI_WorkRayOffset(entry);
#ifdef GI_WORLD_ENABLED
    if(lane==0u)incomplete=0u;
    barrier();
    for(uint ray=lane;ray<rays;ray+=128u)
        if(hitDistance.values[offset+ray]<-1.5 || float(radiance.values[offset+ray].w)<0.0)
            atomicOr(incomplete,1u);
    barrier();
    // Query failure must leave the complete published E/L/moments untouched.
    if(incomplete!=0u)return;
#endif
    bool geometry=(work.w&GI_WORK_REUSE_GEOMETRY)==0u;
    float range=giProbeWork.header.w!=0u?length(vec3(GI_LayoutPosition(giProbeWork.header.z,work.x).w)):
        length(giDispatch.gridParams.xyz);
    range=max(range,1e-6);
    float baseTraceDistance=giDispatch.traceParams.x;
    bool resolveMissDistance=geometry && baseTraceDistance<range && giDispatch.gridParams.w>baseTraceDistance;
    vec3 origin=vec3(0);
    if(resolveMissDistance)
        origin=GI_LayoutPosition(giProbeWork.header.z,work.x).xyz+
            states.values[GI_ProbeStateAddress(giProbeWork.header.z,work.x)].relocationAndConfidence.xyz;
    vec3 nr=Direction(lane,10u),ne=Direction(lane,5u);
    vec4 sumL=vec4(0);vec3 sumE=vec3(0);vec2 sumD=vec2(0);
    float weightL=0,weightE=0,weightD=0;
    for(uint base=0u;base<rays;base+=128u)
    {
        uint ray=base+lane;
        if(ray<rays)
        {
            float d=hitDistance.values[offset+ray];
            vec3 direction=GI_ProbeRayDirection(ray,rays);
            if(d<0.0)
                d=resolveMissDistance?GI_ProbeTraceDistance(giProbeWork.header.z,origin,direction):baseTraceDistance;
            directionDistance[lane]=vec4(direction,clamp(d/range,0.0,1.0));
            vec4 value=vec4(radiance.values[offset+ray]);
#ifdef GI_WORLD_ENABLED
            value.rgb+=gwScatterEvents[offset+ray].rgb;
#endif
            incomingRadiance[lane]=value;
            solidAngleCoverage[lane]=vec2(GI_ProbeRaySolidAngle(ray,rays),clamp(value.w,0.0,1.0));
        }
        barrier();
        for(uint i=0u;i<min(128u,rays-base);++i)
        {
            vec4 sampleRay=directionDistance[i];float omega=solidAngleCoverage[i].x;
            if(lane<25u)
            {
                float w=max(dot(ne,sampleRay.xyz),0.0)*omega;
                sumE+=incomingRadiance[i].rgb*w;weightE+=w;
            }
            if(lane<100u)
            {
                float cosine=dot(nr,sampleRay.xyz);
                float w=pow(clamp((cosine-.75)/.25,0.0,1.0),4.0)*omega;
                sumL+=vec4(incomingRadiance[i].rgb,solidAngleCoverage[i].y)*w;weightL+=w;
                if(geometry)
                {
                    float wd=pow(max(cosine,0.0),giDispatch.visibilityParams.x)*omega;
                    sumD+=vec2(sampleRay.w,sampleRay.w*sampleRay.w)*wd;weightD+=wd;
                }
            }
        }
        barrier();
    }
    // Integral already contains dOmega. Never change angular normalization,
    // transport coverage, relocation or distance moments for a targeted ray.
    if(lane<100u)
    {
        for(uint k=0u;k<2u;++k)
        {
            uvec4 data=giProbeWork.entries[entry].emitters[k];
            if(data.w==0u)continue;
            vec3 direction=GI_EmitterDirection(data),flux=GI_EmitterIntegral(data);
            if(lane<25u)sumE+=flux*max(dot(ne,direction),0.0);
            sumL.rgb+=flux*pow(clamp((dot(nr,direction)-.75)/.25,0.0,1.0),4.0);
        }
    }
    // Black and unseeded directions stay in the denominator. E stores irradiance;
    // L stores directional radiance and coverage, with no temporal accumulation.
    if(lane<25u)irradianceTile[lane]=vec4(sumE*(PI/max(weightE,1e-6)),1);
    if(lane<100u)
    {
        radianceTile[lane]=sumL/max(weightL,1e-6);
        if(geometry)distanceTile[lane]=weightD>1e-6?sumD/weightD:vec2(1);
    }
    barrier();
    ivec3 ebase=AtlasBase(physical,imageSize(irradianceAtlas),GI_IRRADIANCE_OCTA_RES);
    ivec3 rbase=AtlasBase(physical,imageSize(radianceAtlas),GI_RADIANCE_OCTA_RES);
    for(uint i=lane;i<144u;i+=128u)
    {
        ivec2 p=ivec2(i%12u,i/12u),q=BorderSource(p,12)-1;
        uint source=uint(q.y*10+q.x);
        imageStore(radianceAtlas,rbase+ivec3(p,0),radianceTile[source]);
        if(geometry)imageStore(visibilityAtlas,rbase+ivec3(p,0),vec4(distanceTile[source],0,0));
    }
    if(lane<49u)
    {
        ivec2 p=ivec2(lane%7u,lane/7u),q=BorderSource(p,7)-1;
        imageStore(irradianceAtlas,ebase+ivec3(p,0),irradianceTile[q.y*5+q.x]);
    }
}
