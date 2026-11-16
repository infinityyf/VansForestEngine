#ifndef TERRAIN_MATERIAL_PARAMS_GLSL
#define TERRAIN_MATERIAL_PARAMS_GLSL

// 同一逐帧材质块供细分高度和片元 AO 使用，布局保持 16B。
layout(set = 1, binding = 8) uniform TerrainMaterialParams
{
    float heightDetailStrength;
    float fadeStart;
    float ambientOcclusionFloor;
    float padding;
} terrainMaterialParams;

#endif
