#ifndef VANS_TREE_WIND_DATA_GLSL
#define VANS_TREE_WIND_DATA_GLSL
struct TreeWindVertex
{
    vec4 mask;
    vec4 pivotLength;
    vec4 growthFrequency;
    vec4 rippleTilt;
    vec4 motion;
    uvec4 joints;
    vec4 weights;
    vec4 anchorDistance;
};
struct TreeWindBone
{
    mat4 restLocal;
    mat4 inverseBind;
    vec4 response;
    vec4 traits;
    ivec4 hierarchy;
};
// Each resident slot stores the horizontal root velocity for both temporal samples.
struct TreeWindOwner {uint instance;uint frame;float age;float previousAge;vec4 velocity;};
struct TreeWindState {vec4 angle;vec4 velocity;mat4 model;};
struct TreeWindPose {mat4 current;mat4 previous;};
mat3 TreeWindRotation(vec3 axis,float angle)
{
    float l=length(axis);
    if(l<1.e-8 || abs(angle)<1.e-9)return mat3(1);
    axis/=l;float s=sin(angle),c=cos(angle),d=1.-c;
    return mat3(c+axis.x*axis.x*d,axis.y*axis.x*d+axis.z*s,axis.z*axis.x*d-axis.y*s,
        axis.x*axis.y*d-axis.z*s,c+axis.y*axis.y*d,axis.z*axis.y*d+axis.x*s,
        axis.x*axis.z*d+axis.y*s,axis.y*axis.z*d-axis.x*s,c+axis.z*axis.z*d);
}
#endif
