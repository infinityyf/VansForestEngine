#ifndef VANS_PCG_DECAL_SURFACE_GLSL
#define VANS_PCG_DECAL_SURFACE_GLSL

#include "DecalResponse.glsl"

struct VansPcgDecalModifier
{
    vec4 color;
    vec4 normal;
    vec4 roughness;
};

struct VansPcgRoadDecalInputs
{
    vec3 albedo;
    float coverage;
    vec3 tangentNormal;
    float roughness;
    vec3 directionU;
    vec3 directionV;
};

vec3 VansPcgDecalGeometricNormal(vec3 positionDx, vec3 positionDy)
{
    vec3 normal = DecalSafeNormal(cross(positionDy, positionDx), vec3(0.0, 1.0, 0.0));
    return normal.y < 0.0 ? -normal : normal;
}

mat3 VansPcgDecalTangentFrame(vec3 geometricNormal, vec3 directionU, vec3 directionV)
{
    vec3 tangent = DecalSafeNormal(directionU - geometricNormal * dot(directionU, geometricNormal),
        vec3(1.0, 0.0, 0.0));
    vec3 bitangent = cross(geometricNormal, tangent);
    if (dot(bitangent, directionV) < 0.0)
        bitangent = -bitangent;
    return mat3(tangent, bitangent, geometricNormal);
}

VansPcgDecalModifier VansPcgRoadDecalModifier(VansPcgRoadDecalInputs sampled, vec3 normalWS, vec3 response)
{
    vec3 coverage = vec3(sampled.coverage) * response;
    return VansPcgDecalModifier(
        vec4(clamp(sampled.albedo, 0.0, 1.0), coverage.x),
        vec4(normalWS, coverage.y),
        vec4(clamp(sampled.roughness, 0.045, 1.0), 0.0, 0.0, coverage.z));
}

#endif
