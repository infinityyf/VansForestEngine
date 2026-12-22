#include "../GI/GIEmissivePolicy.h"
#include "../GI/GIEmitterSample.glsl"
#include "../GI/GIProbeHit.glsl"
layout(set=0,binding=10,std430) readonly buffer InstanceGIEmissionBuffer { vec4 words[]; } emitterData;

float GI_AreaAt(uint base,uint index)
{
    return emitterData.words[base+1u+index/4u][index%4u];
}

float GI_ProjectedArea(uint base,vec3 direction)
{
    vec3 p=direction/dot(abs(direction),vec3(1));
    if(p.z<0.0)p.xy=(1.0-abs(p.yx))*mix(vec2(-1),vec2(1),greaterThanEqual(p.xy,vec2(0)));
    vec2 uv=(p.xy*.5+.5)*float(GI_EMITTER_SIDE-1u);
    uvec2 ij=min(uvec2(uv),uvec2(GI_EMITTER_SIDE-2u));
    vec2 f=uv-vec2(ij);
    uint k=ij.y*GI_EMITTER_SIDE+ij.x;
    return mix(mix(GI_AreaAt(base,k),GI_AreaAt(base,k+1u),f.x),
        mix(GI_AreaAt(base,k+GI_EMITTER_SIDE),GI_AreaAt(base,k+GI_EMITTER_SIDE+1u),f.x),f.y);
}

// Deterministic importance selection. No frame seed or stochastic light PDF:
// both selected sources are evaluated explicitly, the rest keep their grid quadrature.
void GI_TraceEmitter(uint entry,uint k,vec3 origin)
{
    uvec2 table=uvec2(emitterData.words[emitterData.words.length()-1].xy);
    vec2 importance=vec2(0);
    uvec2 ids=uvec2(0);
    vec2 omega=vec2(0);
    for(uint i=0u;i<table.y;++i)
    {
        uint base=table.x+i*GI_EMITTER_WORDS;
        vec4 source=emitterData.words[base];
        vec3 delta=source.xyz-origin;
        float r2=dot(delta,delta);
        if(r2<1.e-8)continue;
        vec3 direction=delta*inversesqrt(r2);
        float limit=GI_ProbeTraceDistance(giProbeWork.header.z,origin,direction);
        if(r2>limit*limit)continue;
        float angle=GI_ProjectedArea(base,direction)/r2;
        float score=angle*min(source.w,giDispatch.lightingParams.y);
        if(angle>=.20 || score<=max(importance.y,1.e-6))continue;
        uint slot=score>importance.x?0u:1u;
        if(slot==0u){importance.y=importance.x;ids.y=ids.x;omega.y=omega.x;}
        ids[slot]=i+1u;omega[slot]=angle;importance[slot]=score;
    }
    // Both lanes follow the same shortlist. Independent visibility queries run together.
    if(ids[k]==0u)return;
    vec3 delta=emitterData.words[table.x+(ids[k]-1u)*GI_EMITTER_WORDS].xyz-origin;
    float r=length(delta);
    vec3 direction=delta/r;
    uint blend=uint(round(31.0*(1.0-smoothstep(.04,.20,omega[k]))));
    if(blend==0u)return;
    traceRayEXT(tlas,gl_RayFlagsNoneEXT,0xFF,0,0,0,origin,0.0,direction,r+max(.0001,r*.00001),0);
    // A missed central ray cannot represent the source. Leave its ordinary samples intact.
    if(hitResult.hitDistance<0.0)return;
    bool visible=hitResult.emissiveRadiance.w==float(ids[k]) && !GI_ProbeClosedBackface(hitResult.normalHit.w);
    uint code=(ids[k]<<5u)|blend;
    vec3 le=clamp(hitResult.emissiveRadiance.rgb,vec3(0),vec3(giDispatch.lightingParams.y));
    vec3 integral=visible?le*(omega[k]*GI_EmitterFraction(code)):vec3(0);
    giProbeWork.entries[entry].emitters[k]=GI_PackEmitter(direction,hitResult.hitDistance,integral,code);
}
