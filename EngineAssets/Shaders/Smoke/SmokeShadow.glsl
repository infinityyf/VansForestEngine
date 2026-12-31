#ifndef VANS_SMOKE_SHADOW
#define VANS_SMOKE_SHADOW
#include "SmokeViews.glsl"
layout(set=0,binding=LIGHT_SMOKE_MOMENTS_BINDING) uniform sampler2DArray smokeMoments;

#include "SmokeMomentMath.glsl"

float SmokeVisibility(SmokeView view,vec3 world,out float covered)
{
    covered=0.0;
    vec3 delta=world-view.originRange.xyz;
    float axial=dot(delta,view.forwardTan.xyz);
    if (axial<=0.0) return 1.0;
    vec2 ndc=vec2(dot(delta,view.rightExtent.xyz),dot(delta,view.up.xyz))/
        (view.rightExtent.w+axial*view.forwardTan.w);
    float edge=max(abs(ndc.x),abs(ndc.y));
    if (edge>1.00001) return 1.0;
    bool mainLight=view.forwardTan.w==0.0;
    float weight=mainLight ? 1.0-smoothstep(.9,1.0,edge) : 1.0;
    covered=weight*smoke.camera.w;
    float n=float(view.tile.z);
    vec2 texel=vec2(view.tile.xy)+clamp((ndc*.5+.5)*n,vec2(.5),vec2(n-.5));
    vec2 uv=texel/vec2(textureSize(smokeMoments,0).xy);
    float total=textureLod(smokeMoments,vec3(uv,0),0).x;
    if (!(total>1.e-6)) return 1.0;
    float z=2.0*(mainLight ? axial : length(delta))/view.originRange.w-1.0;
    vec4 high=textureLod(smokeMoments,vec3(uv,1),0);
    return exp(-weight*total*SmokePrefix(high/total,z));
}

float SmokeSunVisibility(vec3 world,out float covered)
{
    covered=0.0;
    if (smoke.counts.x==0u) return 1.0;
    return SmokeVisibility(smoke.views[0],world,covered);
}

float SmokeLocalVisibility(vec3 world,uint type,int light,out float covered)
{
    covered=0.0;
    if (type>1u) return 1.0;
    uint count=type==0u ? smoke.counts.y : smoke.counts.z;
    uint start=smoke.counts.x+(type==0u ? 0u : 6u*smoke.counts.y);
    for (uint i=0u;i<count;++i)
    {
        uint index=start+i*(type==0u ? 6u : 1u);
        if (smoke.views[index].tile.w!=uint(light)) continue;
        if (type==0u)
        {
            vec3 d=world-smoke.views[index].originRange.xyz;
            vec3 a=abs(d);
            uint axis=a.x>=a.y && a.x>=a.z ? 0u : (a.y>=a.z ? 1u : 2u);
            index+=2u*axis+(d[axis]<0.0 ? 1u : 0u);
        }
        return SmokeVisibility(smoke.views[index],world,covered);
    }
    return 1.0;
}
float SmokeSunVisibility(vec3 world)
{
    float unused;
    return SmokeSunVisibility(world,unused);
}
float SmokeLocalVisibility(vec3 world,uint type,int light)
{
    float unused;
    return SmokeLocalVisibility(world,type,light,unused);
}
#endif
