#version 450
#extension GL_GOOGLE_include_directive : require
#include "../HairPackedLighting.glsl"

layout(push_constant) uniform Constants { VansTransparencyResolveParamsGPU resolveRegion; };
layout(location=0) out vec4 outHairColor;

void main()
{
    uint scratch;
    if (!HairPackedLightingReady(uvec2(gl_FragCoord.xy), resolveRegion, scratch))
        discard;
    outHairColor = uintBitsToFloat(uvec4(transparencyMetadata[scratch],
        transparencyMetadata[scratch + 1u], transparencyMetadata[scratch + 2u], transparencyMetadata[scratch + 3u]));
}
