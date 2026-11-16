#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require

#include "../../BRDF/TreeLeafData.glsl"

layout(location = 0) in float shadowDepth;
layout(location = 1) in vec2 frag_uv;

layout(set = 0, binding = 50) uniform sampler2D globalPBRTextures[];

layout(push_constant) uniform TreeShadowPC
{
    int materialIndex;
    int objectIndex;
    uint visibleOffset;
    int cascadeIndex;
    uint alphaTestEnabled;
    layout(offset = 36) float alphaFootprintScale;
} pc;

layout(location = 0) out vec4 outPut;

void main()
{
    int materialIndex = nonuniformEXT(pc.materialIndex);
    float alphaClip = clamp(GetTreeLeafMaterialPayload(materialIndex).scattering.w, 0.0, 1.0);
    if (pc.alphaTestEnabled != 0u)
    {
        // 交接处的两级网格投影使用同一世界空间透明度采样足迹。
        int alphaTexture = nonuniformEXT(materialIndex * 5);
        float scale = pc.alphaFootprintScale;
        float alpha = scale != 1.0
            ? textureGrad(globalPBRTextures[alphaTexture], frag_uv, dFdx(frag_uv) * scale, dFdy(frag_uv) * scale).a
            : texture(globalPBRTextures[alphaTexture], frag_uv).a;
        if (alpha < alphaClip)
            discard;
    }

    outPut = vec4(shadowDepth);
}
