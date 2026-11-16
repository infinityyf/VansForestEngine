#ifndef TERRAIN_SPLAT_WEIGHTS_GLSL
#define TERRAIN_SPLAT_WEIGHTS_GLSL

#include "TerrainParameters.glsl"

layout(set = 1, binding = 1) uniform sampler2D splatMap0;
layout(set = 1, binding = 2) uniform sampler2D splatMap1;
layout(set = 1, binding = 5) uniform sampler2D terrainRoughness[8];

const float TerrainLayerWeightCutoff = 0.001;

float TerrainCenteredLayerHeight(int layer, float height)
{
    float lastMip = float(max(textureQueryLevels(terrainRoughness[layer]) - 1, 0));
    float center = textureLod(terrainRoughness[layer], vec2(0.5), lastMip).b;
    return clamp((height - center) / max(max(center, 1.0 - center), TerrainLayerWeightCutoff), -1.0, 1.0);
}

int TerrainLayerCount()
{
    return clamp(terrainParams.layerCountPacked.x, 1, 8);
}

void TerrainSampleLayerWeights(vec2 uv, int layerCount, out float weights[8])
{
    // 两张可编辑的线性控制图只有 mip 0，所有阶段使用相同的过滤。
    vec4 a = textureLod(splatMap0, uv, 0.0);
    vec4 b = textureLod(splatMap1, uv, 0.0);
    weights = float[8](a.r, a.g, a.b, a.a, b.r, b.g, b.b, b.a);
    float total = 0.0;
    for (int i = 0; i < layerCount; ++i)
        total += weights[i];
    if (total <= TerrainLayerWeightCutoff)
    {
        weights[0] = 1.0;
        total = 1.0;
    }
    for (int i = 0; i < layerCount; ++i)
        weights[i] /= total;
}

#endif
