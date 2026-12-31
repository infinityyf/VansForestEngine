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
    uint row = uint(gl_VertexIndex);
    uint base = agent * draw.boneCount;
    CrowdBone result = CrowdBone(mat4(0.0), mat4(0.0));
    float totalWeight = 0.0;
    for (int group = 0; group < 2; ++group)
    {
        CrowdSkinVertex source = skin.vertices[row];
        uint offset = uint(source.joints.x) >> 8;
        source.joints.x &= 255;
        for (int i = 0; i < 4; ++i)
        {
            float weight = source.weights[i];
            int joint = source.joints[i];
            if (weight <= 0.0 || uint(joint) >= draw.boneCount) continue;
            CrowdBone bone = palettes.bones[base + uint(joint)];
            result.current += weight * bone.current;
            result.previous += weight * bone.previous;
            totalWeight += weight;
        }
        if (offset == 0u) break;
        row += offset;
    }
    if (totalWeight <= 0.0)
        return CrowdBone(mat4(1.0), mat4(1.0));
    return CrowdBone(result.current / totalWeight, result.previous / totalWeight);
}

#endif
