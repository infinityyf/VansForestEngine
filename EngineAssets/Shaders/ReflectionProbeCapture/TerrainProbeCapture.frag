#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require

#define REFLECTION_CAPTURE_SET 2
#include "ReflectionProbeCaptureLighting.glsl"
#include "../Terrain/TerrainSurface.glsl"
#include "../Terrain/TerrainMaterialParams.glsl"
#include "../Terrain/TerrainHeightfieldNormal.glsl"
#include "../Terrain/TerrainNormalFrame.glsl"
#include "ReflectionProbeTerrainDecals.glsl"

layout(set = 1, binding = 0) uniform sampler2D heightMap;
layout(location = 0) in vec2 terrainUV;
layout(location = 1) in vec3 worldPosition;
layout(location = 0) out vec4 outColor;

void main()
{
    TerrainSurface surface = TerrainEvaluateSurface(terrainUV, dFdx(terrainUV), dFdy(terrainUV));
    vec3 geometric = TerrainSampleHeightfieldNormal(heightMap, terrainUV,
        terrainParams.heightfieldParams.x, terrainParams.heightfieldParams.y, vec2(0.0));
    vec3 normal = normalize(TerrainCotangentFrame(geometric, worldPosition, terrainUV) * surface.tangentNormal);
    vec3 dx = dFdx(worldPosition), dy = dFdy(worldPosition);
    float footprint = max(length(dx), length(dy));
    float ao = max(surface.ao, terrainMaterialParams.ambientOcclusionFloor);
    ApplyCaptureTerrainDecals(terrainUV, worldPosition, dx, dy, geometric, surface.albedo, normal, surface.roughness, ao);
    vec3 radiance = ShadeCapturePbr(worldPosition, geometric, normal, max(surface.albedo, vec3(0.0)),
        clamp(surface.roughness, 0.045, 1.0), 0.0, ao, footprint, vec3(0.04));
    outColor = vec4(max(radiance, vec3(0.0)), 1.0);
}
