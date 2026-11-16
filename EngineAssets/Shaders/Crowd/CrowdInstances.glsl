#ifndef VANS_CROWD_INSTANCES_GLSL
#define VANS_CROWD_INSTANCES_GLSL

struct CrowdInstance
{
    mat4 model;
    mat4 previousModel;
    vec4 sphere;
    vec4 previousSphere;
    uvec4 frames;
    uvec4 previousFrames;
    vec4 weights;
    vec4 previousWeights;
    uvec4 appearance;
};

struct CrowdBone
{
    mat4 current;
    mat4 previous;
};

layout(std430, set = 1, binding = 0) readonly buffer CrowdInstances
{
    CrowdInstance instances[];
};

#endif
