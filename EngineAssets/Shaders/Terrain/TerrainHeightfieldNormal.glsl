#ifndef TERRAIN_HEIGHTFIELD_NORMAL_GLSL
#define TERRAIN_HEIGHTFIELD_NORMAL_GLSL

vec3 TerrainSampleHeightfieldNormal(sampler2D heightfield, vec2 heightUV,
    float worldSize, float heightScale, vec2 detailGradient)
{
    ivec2 heightSize = max(textureSize(heightfield, 0), ivec2(2));
    vec2 texelUV = 1.0 / vec2(heightSize - ivec2(1));
    vec2 worldStep = vec2(worldSize) * texelUV;
    float left = textureLod(heightfield, heightUV - vec2(texelUV.x, 0.0), 0.0).r * heightScale;
    float right = textureLod(heightfield, heightUV + vec2(texelUV.x, 0.0), 0.0).r * heightScale;
    float top = textureLod(heightfield, heightUV - vec2(0.0, texelUV.y), 0.0).r * heightScale;
    float bottom = textureLod(heightfield, heightUV + vec2(0.0, texelUV.y), 0.0).r * heightScale;
    vec2 slope = vec2(right - left, bottom - top) / (2.0 * worldStep) + detailGradient;
    return normalize(vec3(-slope.x, 1.0, -slope.y));
}

#endif
