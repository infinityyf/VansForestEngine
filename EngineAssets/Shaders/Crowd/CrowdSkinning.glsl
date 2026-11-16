#ifndef VANS_CROWD_SKINNING_GLSL
#define VANS_CROWD_SKINNING_GLSL

#include "CrowdInstances.glsl"

layout(std430, set = 1, binding = 2) readonly buffer CrowdPalettes { CrowdBone bones[]; } palettes;
layout(std430, set = 1, binding = 3) readonly buffer CrowdVisible { uint indices[]; } visible;

struct CrowdSkinVertex
{
    ivec4 joints;
    vec4 weights;
};
layout(std430, set = 2, binding = 0) readonly buffer CrowdSkinVertices
{
    CrowdSkinVertex vertices[];
} skin;

layout(push_constant) uniform CrowdDrawParams
{
    uint boneCount;
    uint materialSlot;
    uint cascade;
} draw;

CrowdBone skinMatrix(uint agent)
{
    CrowdSkinVertex source = skin.vertices[gl_VertexIndex];
    uint base = agent * draw.boneCount;
    CrowdBone result = CrowdBone(mat4(0.0), mat4(0.0));
    float totalWeight = 0.0;
    for (int influence = 0; influence < 4; ++influence)
    {
        float weight = source.weights[influence];
        int joint = source.joints[influence];
        if (weight <= 0.0 || joint < 0 || uint(joint) >= draw.boneCount)
            continue;
        CrowdBone bone = palettes.bones[base + uint(joint)];
        result.current += weight * bone.current;
        result.previous += weight * bone.previous;
        totalWeight += weight;
    }
    if (totalWeight <= 0.0)
        return CrowdBone(mat4(1.0), mat4(1.0));
    return CrowdBone(result.current / totalWeight, result.previous / totalWeight);
}

#endif
