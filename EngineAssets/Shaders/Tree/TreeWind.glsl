#ifndef VANS_TREE_WIND_GLSL
#define VANS_TREE_WIND_GLSL
#include "../Weather/Wind.glsl"
#include "TreeWindData.glsl"
#include "TreeWindLeaf.glsl"
layout(std430,set=3,binding=2) readonly buffer TreeWindVertices {TreeWindVertex treeWindVertices[];};
layout(std430,set=3,binding=3) readonly buffer TreeWindPoses {TreeWindPose treeWindPoses[];};
layout(std430,set=3,binding=4) readonly buffer TreeWindSlots {uint treeWindSlots[];};
struct TreeWindOwner {uint instance;uint frame;float age;float previousAge;};
layout(std430,set=3,binding=5) readonly buffer TreeWindOwners {TreeWindOwner treeWindOwners[];};
float TreeWindDistanceGain(vec3 root,vec3 viewPosition,float fullDistance,float exitDistance)
{return 1.-smoothstep(fullDistance,exitDistance,distance(root,viewPosition));}
void TreeWindDeform(inout vec3 p,inout vec3 n,inout vec3 tangent,uint vertexIndex,uint treeIndex,uint boneCount,
    mat4 model,vec4 directionSpeed,vec4 clock,float phase,bool previous,float amplitude,float warmupSeconds)
{
    if(boneCount==0u)return;
    uint slot=treeWindSlots[treeIndex];
    if(slot==0xffffffffu)return;
    TreeWindOwner owner=treeWindOwners[slot];
    if(owner.instance!=treeIndex+1u)return;
    float age=previous?owner.previousAge:owner.age;
    float gain=amplitude*clamp(age/max(warmupSeconds,1.e-5),0.,1.);
    if(gain<=0.)return;
    vec3 restP=p,restN=n,restT=tangent;
    TreeWindVertex v=treeWindVertices[vertexIndex];
    TreeLeafWind(p,n,tangent,v,model,directionSpeed,clock,phase);
    uint base=slot*boneCount;
    mat4 skin=mat4(0.);
    for(uint i=0u;i<4u;++i)if(v.weights[i]>0.) {
        TreeWindPose pose=treeWindPoses[base+v.joints[i]];
        skin+=(previous?pose.previous:pose.current)*v.weights[i];
    }
    p=(skin*vec4(p,1)).xyz;
    mat3 basis=mat3(skin);n=transpose(inverse(basis))*n;tangent=basis*tangent;
    p=mix(restP,p,gain);n=normalize(mix(restN,n,gain));tangent=normalize(mix(restT,tangent,gain));
}
#endif
