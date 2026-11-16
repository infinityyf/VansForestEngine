#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require
#include "ReflectionProbeTreeMaterial.glsl"

layout(set = 2, binding = 8) uniform sampler2D visibilityPositive;
layout(set = 2, binding = 9) uniform sampler2D visibilityNegative;
layout(location = 0) in vec2 tileUV;
layout(location = 1) flat in uint tileIndex;
layout(location = 2) in vec3 worldPosition;
layout(location = 3) flat in mat3 normalMatrix;
layout(location = 0) out vec4 outColor;

void main()
{
    float footprint = max(length(dFdx(worldPosition)), length(dFdy(worldPosition)));
    int slot = treeDraw.material.x * 5;
    vec2 grid = treeDraw.atlasLayout.zw;
    vec2 pixels = vec2(textureSize(globalPBRTextures[nonuniformEXT(slot)], 0)) / grid;
    vec2 tileOrigin = vec2(tileIndex % uint(grid.x), tileIndex / uint(grid.x));
    vec2 dx = dFdx(tileUV) * pixels;
    vec2 dy = dFdy(tileUV) * pixels;
    float mip = clamp(0.5 * log2(max(max(dot(dx, dx), dot(dy, dy)), 1e-8)),
        0.0, max(0.0, log2(min(pixels.x, pixels.y) / 16.0)));
    vec2 margin = vec2(exp2(mip) * 0.5) / pixels;
    vec2 sampleUV = (tileOrigin + clamp(tileUV, margin, 1.0 - margin)) / grid;
    vec4 color = textureLod(globalPBRTextures[nonuniformEXT(slot)], sampleUV, mip);
    if (color.a < 0.5) discard;
    vec4 normalCoverage = textureLod(globalPBRTextures[nonuniformEXT(slot + 1)], sampleUV, mip);
    vec3 normal = normalize(normalMatrix * (normalCoverage.rgb * 2.0 - 1.0));
    vec4 surface = clamp(textureLod(globalPBRTextures[nonuniformEXT(slot + 2)], sampleUV, mip) /
        max(normalCoverage.a, 1.0 / 255.0), 0.0, 1.0);

    float sunVisibility = 1.0;
    if (captureSun.directionIntensity.w > 0.0)
    {
        vec2 visibilityPixels = vec2(textureSize(visibilityPositive, 0)) / grid;
        float visibilityMip = clamp(mip + log2(visibilityPixels.x / pixels.x),
            0.0, max(0.0, log2(visibilityPixels.x / 4.0)));
        vec2 visibilityMargin = vec2(exp2(visibilityMip) * 0.5) / visibilityPixels;
        vec2 visibilityUV = (tileOrigin + clamp(tileUV, visibilityMargin, 1.0 - visibilityMargin)) / grid;
        vec3 positive = textureLod(visibilityPositive, visibilityUV, visibilityMip).rgb;
        vec3 negative = textureLod(visibilityNegative, visibilityUV, visibilityMip).rgb;
        vec3 lightOS = normalize(transpose(normalMatrix) * captureSun.directionIntensity.xyz);
        sunVisibility = clamp(dot(lightOS * lightOS, mix(negative, positive, step(vec3(0.0), lightOS))), 0.0, 1.0);
    }
    outColor = ShadeCaptureTree(worldPosition, normal, normal, color.rgb,
        surface.r, surface.g, surface.b, surface.a, footprint, GetTreeLeafMaterialPayload(treeDraw.material.x), sunVisibility);
}
