#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require
#include "ReflectionProbeCaptureMaterial.glsl"

layout(location = 0) in vec2 fragUV;
layout(push_constant) uniform BakeShadowDraw
{
    mat4 model;
    ivec4 material;
} bakeShadowDraw;

void main()
{
    int materialIndex = bakeShadowDraw.material.x;
    if (materialIndex >= 0)
    {
        float cutoff = materialDataBuffer.materials[materialIndex].alphaCutoff;
        if (texture(globalPBRTextures[nonuniformEXT(materialIndex * 5)], fragUV).a < cutoff)
            discard;
    }
}
