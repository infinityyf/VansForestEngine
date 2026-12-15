#ifndef TERRAIN_SURFACE_GLSL
#define TERRAIN_SURFACE_GLSL
#include "../Common/TangentNormal.glsl"

#include "TerrainSplatWeights.glsl"

layout(set = 1, binding = 3) uniform sampler2D terrainAlbedos[8];
layout(set = 1, binding = 4) uniform sampler2D terrainNormals[8];

struct TerrainSurface
{
    vec3 albedo;
    vec3 tangentNormal;
    float roughness;
    float ao;
};

TerrainSurface TerrainEvaluateSurface(vec2 uv, vec2 uvDx, vec2 uvDy)
{
    int layerCount = TerrainLayerCount();
    float weights[8];
    TerrainSampleLayerWeights(uv, layerCount, weights);

    TerrainSurface surface = TerrainSurface(vec3(0.0), vec3(0.0), 0.0, 0.0);
    float totalWeight = 0.0;
    for (int i = 0; i < layerCount; ++i)
    {
        float weight = weights[i];
        if (weight <= TerrainLayerWeightCutoff)
            continue;

        float tiling = terrainParams.tilingFactors[i];
        vec2 layerUv = uv * tiling;
        vec2 layerDx = uvDx * tiling;
        vec2 layerDy = uvDy * tiling;
        vec4 mask = textureGrad(terrainRoughness[i], layerUv, layerDx, layerDy);
        // Modulate painted transitions with local relief. Flat height masks and
        // single-layer regions keep their authored contribution.
        if (weight < 1.0 - TerrainLayerWeightCutoff)
            weight *= exp2(2.0 * TerrainCenteredLayerHeight(i, mask.b));
        totalWeight += weight;
        surface.albedo += textureGrad(terrainAlbedos[i], layerUv, layerDx, layerDy).rgb * weight;
        surface.tangentNormal +=
            (VansDecodeTangentNormal(textureGrad(terrainNormals[i], layerUv, layerDx, layerDy).rgb)) * weight;
        surface.roughness += (1.0 - mask.a) * weight;
        surface.ao += mask.g * weight;
    }

    float inverseWeight = 1.0 / totalWeight;
    surface.albedo *= inverseWeight;
    surface.roughness *= inverseWeight;
    surface.ao *= inverseWeight;
    surface.tangentNormal = dot(surface.tangentNormal, surface.tangentNormal) > 1e-8
        ? normalize(surface.tangentNormal) : vec3(0.0, 0.0, 1.0);
    return surface;
}

#endif
