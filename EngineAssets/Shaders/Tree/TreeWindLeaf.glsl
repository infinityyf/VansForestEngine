#ifndef VANS_TREE_WIND_LEAF_GLSL
#define VANS_TREE_WIND_LEAF_GLSL
#include "../Weather/Wind.glsl"
#include "TreeWindData.glsl"
#include "TreeWindResponse.glsl"
// Compose bend and petiole roll with one normalized quaternion. The
// Cayley form is stable at zero and needs no trigonometry or normalized axis.
vec3 TreeLeafRotate(vec3 v,vec3 halfTurn,float factor)
{
    return v+factor*cross(halfTurn,v+cross(halfTurn,v));
}

void TreeLeafWind(inout vec3 p,inout vec3 n,inout vec3 tangent,TreeWindVertex v,
    mat4 model,vec2 flow,vec4 clock,float instancePhase)
{
    if(v.mask.b<=1.e-7 || v.motion.z<=0.)return;
    float speed=length(flow);
    if(speed<=1.e-7)return;
    float strength=TreeWindAmplitude(speed,5.);
    vec3 wind=normalize(inverse(mat3(model))*vec3(flow.x,0.,flow.y));
    vec3 pivot=v.pivotLength.xyz,growth=v.growthFrequency.xyz;
    float frequency=v.growthFrequency.w,seed=v.mask.g,edge=v.mask.r;
    float cluster=v.mask.a+instancePhase;
    vec3 relative=p-pivot;
    float u=dot(relative,growth)/max(v.pivotLength.w,.0001);
    vec3 leafNormal=v.rippleTilt.xyz;
    vec3 across=cross(growth,wind);
    float facing=dot(leafNormal,wind);
    // Signed pressure aligns a leaf edge-on. Flutter peaks on exposed faces,
    // then relaxes continuously as the leaf turns parallel to the wind.
    float pressure=2.*facing*dot(across,leafNormal);
    float rock=WindWave(clock.z+cluster*.67+seed*.17);
    float beat=clock.w*frequency+seed;
    float flutter=WindOscillation(clock.w*frequency*.64+seed+cluster*.31+.13*rock,seed*.731);
    float ripple=WindWave(beat-.39*u+.12*flutter);
    float base=v.mask.b*strength*v.motion.z;
    float tilt=v.rippleTilt.w*base*(.62+.28*rock+.10*flutter);
    float compliance=min(.36,v.motion.x*10.)*clamp(v.motion.w,0.,1.);
    float twist=compliance*base*(.45*pressure+(.44+.55*abs(facing))*flutter);
    vec3 halfTurn=.5*(across*tilt+growth*twist);
    float factor=2./(1.+dot(halfTurn,halfTurn));
    float lift=v.motion.y*base*(.26+.74*edge)*(.75*ripple+.25*flutter);
    vec3 deformed=TreeLeafRotate(relative+leafNormal*lift,halfTurn,factor);
    float length2=dot(deformed,deformed);
    p=pivot+(length2>1.e-24?deformed*sqrt(dot(relative,relative)/length2):relative);
    n=TreeLeafRotate(n,halfTurn,factor);
    tangent=TreeLeafRotate(tangent,halfTurn,factor);
}
#endif
