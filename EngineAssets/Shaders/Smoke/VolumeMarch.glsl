#ifndef VANS_VOLUME_MARCH
#define VANS_VOLUME_MARCH
#include "VolumeSampling.glsl"
layout(set=0,binding=VOLUME_LIGHTING_BINDING) uniform sampler3D volumeLighting;

vec3 VolumeLightAt(uint i,vec3 pos)
{
    float n=float(svt.counts.w);
    vec3 texel=clamp((pos+.5)*n,vec3(.5),vec3(n-.5));
    texel.z+=float(i)*n;
    return textureLod(volumeLighting,texel/vec3(textureSize(volumeLighting,0)),0).rgb;
}

vec3 VolumeSegmentWeight(vec3 tau)
{
    // (1-exp(-tau))/tau, including the optically thin emission limit.
    return mix(1.0-.5*tau,(1.0-exp(-tau))/max(tau,vec3(1.e-6)),greaterThan(tau,vec3(.001)));
}

struct VolumeGridPrefix
{
    float gridLo,gridHi;
    vec3 prevS,prevTau;
    bool valid;
};

// Both traversals probe just inside the current cell and stop at the same
// clip/brick boundaries. An empty run shorter than a step still needs a sample.
bool LimitVolumeStep(VolumeInstance v,vec3 ray,vec3 span,float t,inout float next)
{
    vec3 p=cameraPosition.xyz+ray*(t+.0001*span.z);
    float empty=VolumeEmptyDistance(v,(v.toLocal*vec4(p,1)).xyz,ray);
    next=min(next,min(span.y,t+max(empty,span.z)));
    return empty<=span.z;
}

float EnsureVolumeProgress(float t,float next,float end)
{
    return next>t ? next : min(end,t+max(.00001,t*1.e-6));
}

void AccumulateVolume(uint i,VolumeInstance v,vec3 world,inout vec3 src,inout float sigma)
{
    vec3 localPos=(v.toLocal*vec4(world,1)).xyz;
    vec2 rg=VolumeChannels(v,localPos);
    float extinction=rg.x*v.albedoExtinction.a;
    sigma+=extinction;
    if (extinction>0.0) src+=VolumeLightAt(i,localPos)*v.albedoExtinction.rgb*extinction;
    src+=VolumeEmission(v,rg.y);
}

bool IntegrateVolumeInterval(vec2 uv,vec3 ray,float t,float next,vec3 src,float sigma,
    inout VolumeGridPrefix grid,inout vec3 scattering,inout vec3 opticalDepth)
{
    float ds=next-t;
    vec3 baseS,baseTau;
    if (t>=grid.gridLo && next<=grid.gridHi)
    {
        if (!grid.valid)
        {
            float z=NearMediaViewDepthFromRayDistance(ray,t);
            grid.prevS=SampleNearMediaScatteringAt(uv,z);
            grid.prevTau=SampleNearMediaOpticalDepthAt(uv,z);
        }
        float z=NearMediaViewDepthFromRayDistance(ray,next);
        vec3 lastS=SampleNearMediaScatteringAt(uv,z);
        vec3 lastTau=SampleNearMediaOpticalDepthAt(uv,z);
        ExtractCumulativeInterval(grid.prevS,grid.prevTau,lastS,lastTau,baseS,baseTau);
        grid.prevS=lastS;
        grid.prevTau=lastTau;
        grid.valid=true;
    }
    else
    {
        ExtractGridMediaInterval(uv,ray,t,next,baseS,baseTau);
        grid.valid=false;
    }
    vec3 tau=baseTau+vec3(sigma*ds);
    vec3 combined=(baseS/VolumeSegmentWeight(baseTau)+src*ds)*VolumeSegmentWeight(tau);
    ComposeInterval(scattering,opticalDepth,combined,tau);
    return min(min(opticalDepth.r,opticalDepth.g),opticalDepth.b)>16.0;
}

// All intervals ending at an opaque surface or a transparent layer use this
// same prefix. Overlapping clips add source and extinction before integration.
void ExtractBaseMediaInterval(vec2 uv,vec3 ray,float start,float end,
    out vec3 scattering,out vec3 opticalDepth)
{
    uint mask=0u;
    vec3 spans[VOLUME_MAX_INSTANCES];
    float t=end;
    if (svt.counts.z!=0u && end>start)
    for (uint i=0u;i<svt.counts.x;++i)
    {
        VolumeInstance v=svt.items[i];
        if (v.grid.w!=0u) continue;
        float lo=start,hi=end;
        if (!VolumeBoundsSegment(v.toLocal,cameraPosition.xyz,ray,v.lower.xyz,v.upper.xyz,lo,hi)) continue;
        mask|=1u<<i;
        spans[i]=vec3(lo,hi,max(VolumeStep(v,ray),(hi-lo)/1536.0));
        t=min(t,lo);
    }
    ExtractGridMediaInterval(uv,ray,start,t,scattering,opticalDepth);
    if (mask==0u) return;
    // Cache the cumulative grid prefix at shared step boundaries. Each segment
    // then needs one trilinear pair instead of two and no far lookup inside the grid.
    float gridLo=NearMediaRayDistanceFromViewDepth(ray,uLocalMedia.depthRangeAndGrid.x);
    float gridHi=NearMediaRayDistanceFromViewDepth(ray,uLocalMedia.depthRangeAndGrid.y);
    VolumeGridPrefix grid=VolumeGridPrefix(gridLo,gridHi,vec3(0),vec3(0),false);
    // One hit is common even with many instances. Keep its transform and stride
    // live across steps, without iterating two masks or indexing spans per step.
    if (bitCount(mask)==1)
    {
        uint i=uint(findLSB(mask));
        vec3 span=spans[i];
        VolumeInstance v=svt.items[i];
        for (int iter=0;iter<16384 && t<span.y;++iter)
        {
            float next=end;
            bool live=LimitVolumeStep(v,ray,span,t,next);
            next=EnsureVolumeProgress(t,next,end);
            vec3 src=vec3(0);
            float sigma=0.0;
            if (live)
                AccumulateVolume(i,v,cameraPosition.xyz+ray*(t+.5*(next-t)),src,sigma);
            if (IntegrateVolumeInterval(uv,ray,t,next,src,sigma,grid,scattering,opticalDepth)) return;
            t=next;
        }
        if (t>=span.y && t<end)
            IntegrateVolumeInterval(uv,ray,t,end,vec3(0),0.0,grid,scattering,opticalDepth);
        return;
    }
    for (int iter=0;iter<16384 && t<end && mask!=0u;++iter)
    {
        float next=end;
        uint live=0u;
        uint candidates=mask;
        while (candidates!=0u)
        {
            uint i=uint(findLSB(candidates));
            candidates&=candidates-1u;
            vec3 span=spans[i];
            if (t>=span.y) { mask&=~(1u<<i); continue; }
            if (t<span.x) { next=min(next,span.x); continue; }
            if (LimitVolumeStep(svt.items[i],ray,span,t,next)) live|=1u<<i;
        }
        next=EnsureVolumeProgress(t,next,end);
        float ds=next-t;
        vec3 src=vec3(0);
        float sigma=0.0;
        vec3 world=cameraPosition.xyz+ray*(t+.5*ds);
        while (live!=0u)
        {
            uint i=uint(findLSB(live));
            live&=live-1u;
            AccumulateVolume(i,svt.items[i],world,src,sigma);
        }
        if (IntegrateVolumeInterval(uv,ray,t,next,src,sigma,grid,scattering,opticalDepth)) return;
        t=next;
    }
}
#endif
