#ifndef VANS_REFLECTION_PROBE_CAPTURE_MATERIAL_GLSL
#define VANS_REFLECTION_PROBE_CAPTURE_MATERIAL_GLSL
#include "../BRDF/PBRSpecular.glsl"

struct MaterialPayload
{
    vec4 albedo;
    float roughness;
    float metallic;
    float ao;
    float alphaCutoff;
};

layout(set = 0, binding = 2, std430) readonly buffer MaterialData
{
    MaterialPayload materials[];
} materialDataBuffer;

layout(set = 0, binding = 50) uniform sampler2D globalPBRTextures[];

#endif
