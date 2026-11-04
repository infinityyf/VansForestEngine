#ifndef VANS_TREE_WIND_LEAF_GLSL
#define VANS_TREE_WIND_LEAF_GLSL
#include "../Weather/Wind.glsl"
#include "TreeWindData.glsl"
#include "TreeWindResponse.glsl"
void TreeLeafWind(inout vec3 p,inout vec3 n,inout vec3 tangent,TreeWindVertex v,
    mat4 model,vec4 directionSpeed,vec4 clock,float instancePhase)
{
    float strength=TreeWindAmplitude(directionSpeed.w,5.);
    if(strength<=0. || v.mask.b<=1.e-7 || v.motion.z<=0.)return;
    vec3 wind=normalize(inverse(mat3(model))*directionSpeed.xyz);
    vec3 pivot=v.pivotLength.xyz,growth=v.growthFrequency.xyz;
    float frequency=v.growthFrequency.w,seed=v.mask.g,edge=v.mask.r;
    float cluster=v.mask.a+instancePhase;
    float travel=TreeWindSpatialPhase((model*vec4(pivot,1)).xyz,directionSpeed.xyz,clock);
    float coarse=WindOscillation(travel+cluster*.25,.173);
    float slow=.65*coarse+.35*WindOscillation(clock.z+seed*.67+travel*.15,seed*.317);
    float medium=WindOscillation(clock.w*frequency*.42+seed+travel*.35,seed*.731);
    vec3 relative=p-pivot;
    float u=dot(relative,growth)/max(v.pivotLength.w,.0001);
    float fast=WindOscillation(clock.w*frequency+seed+u*.3+coarse*.25,seed*.731);
    float advected=WindWave(dot((model*vec4(p,1)).xyz,directionSpeed.xyz)*1.3-clock.w*.85+seed*.19+cluster*.3);
    vec3 axis=cross(growth,wind);float alignment=length(axis);
    float base=v.mask.b*strength,rippleBase=v.mask.b*TreeWindAmplitude(directionSpeed.w,7.),chaos=.725;
    float tilt=v.rippleTilt.w*base*alignment*(.55+slow*chaos*.45);
    float twist=v.motion.x*base*medium*chaos;
    mat3 rotation=TreeWindRotation(axis,tilt)*TreeWindRotation(growth,twist);
    vec3 deformed=rotation*relative;
    float planar=v.motion.y*rippleBase*(.3+edge*.7)*fast*chaos;
    float directional=v.motion.y*rippleBase*.35*advected;
    deformed+=v.rippleTilt.xyz*planar+wind*directional;
    float originalLength=length(relative),newLength=length(deformed);
    p=pivot+(newLength>1.e-12?deformed*(originalLength/newLength):relative);
    n=rotation*n;tangent=rotation*tangent;
}
#endif
