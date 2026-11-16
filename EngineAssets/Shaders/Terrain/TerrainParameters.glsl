#ifndef TERRAIN_PARAMETERS_GLSL
#define TERRAIN_PARAMETERS_GLSL

layout(set = 1, binding = 6, std140) uniform TerrainParams
{
    ivec4 layerCountPacked;
    float tilingFactors[8];
    vec4 heightfieldParams;
} terrainParams;

#endif
