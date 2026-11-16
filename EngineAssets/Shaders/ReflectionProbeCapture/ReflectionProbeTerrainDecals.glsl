#ifndef VANS_REFLECTION_PROBE_TERRAIN_DECALS_GLSL
#define VANS_REFLECTION_PROBE_TERRAIN_DECALS_GLSL

#include "ReflectionProbeCaptureMaterial.glsl"
#include "../Common/CustomMaterialData.glsl"
#include "../Decal/DecalReceiverFilter.glsl"

#include "../Decal/PcgProjectedDecal.glsl"
#include "../Decal/PcgRvtDecalComposition.glsl"

struct CaptureTerrainDecalTriangle
{
    vec4 originDepth;
    vec4 edge1Uv2X;
    vec4 edge2Uv2Y;
    vec4 uv01;
    vec4 fadeRange;
    ivec4 material; // material index, road flag, minimum normal dot bits
};

layout(std430, set = 3, binding = 0) readonly buffer CaptureTerrainDecalTriangles
{
    CaptureTerrainDecalTriangle triangles[];
} captureTerrainDecals;

layout(std430, set = 3, binding = 1) readonly buffer CaptureTerrainDecalGrid
{
    uint axis;
    uint words[]; // one offset/count pair per cell, followed by ordered triangle indices
} captureTerrainDecalGrid;

void ApplyCaptureTerrainDecals(vec2 terrainUV, vec3 position, vec3 dx, vec3 dy, vec3 geometric,
    inout vec3 albedo, inout vec3 normal, inout float roughness, inout float ao)
{
    uint axis = captureTerrainDecalGrid.axis;
    if (axis == 0u)
        return;
    uvec2 cell = min(uvec2(clamp(terrainUV, vec2(0.0), vec2(1.0)) * float(axis)), uvec2(axis - 1u));
    uint range = (cell.y * axis + cell.x) * 2u;
    uint offset = captureTerrainDecalGrid.words[range];
    uint count = captureTerrainDecalGrid.words[range + 1u];
    if (count == 0u)
        return;

    VansPcgDecalModifier accumulated = VansEmptyPcgDecalModifier();
    for (uint i = 0u; i < count; ++i)
    {
        CaptureTerrainDecalTriangle source = captureTerrainDecals.triangles[captureTerrainDecalGrid.words[offset + i]];
        VansPcgDecalTriangle triangle = VansPcgDecalTriangle(source.originDepth, source.edge1Uv2X.xyz,
            source.edge2Uv2Y.xyz, source.uv01, vec2(source.edge1Uv2X.w, source.edge2Uv2Y.w));
        VansPcgDecalProjection projection;
        if (!VansProjectPcgDecal(triangle, position, dx, dy, projection))
            continue;

        int index = source.material.x;
        VansPcgDecalModifier front;
        if (source.material.y != 0)
        {
            MaterialPayload material = materialDataBuffer.materials[index];
            VansPcgRoadDecalInputs sampled;
            if (!VansSamplePcgRoadDecal(triangle, projection, index, material.albedo.rgb, material.roughness, sampled))
                continue;
            mat3 tangent = VansPcgDecalTangentFrame(geometric, sampled.directionU, sampled.directionV);
            vec3 roadNormal = DecalSafeNormal(tangent * sampled.tangentNormal, geometric);
            front = VansPcgRoadDecalModifier(sampled, roadNormal, vec3(1.0));
        }
        else
        {
            if (!DecalNormalMatches(geometric, vec3(0.0, 1.0, 0.0), intBitsToFloat(source.material.z)))
                continue;
            CustomMaterialPayload material = customMaterialDataBuffer.materials[index];
            if (!VansSamplePcgMaterialDecal(triangle, projection, source.fadeRange.xyz,
                position, dx, dy, geometric, vec3(1.0), material.values, material.textureIndices, front))
                continue;
        }
        accumulated.color = accumulated.color * (1.0 - front.color.a) + VansPremultiplyPcgDecal(front.color);
        accumulated.normal = accumulated.normal * (1.0 - front.normal.a) + VansPremultiplyPcgDecal(front.normal);
        accumulated.roughness = accumulated.roughness * (1.0 - front.roughness.a) + VansPremultiplyPcgDecal(front.roughness);
    }
    ApplyDecalModifiers(MATERIAL_ID_TERRAIN, accumulated.color, accumulated.normal, accumulated.roughness,
        albedo, normal, roughness);
    ao = clamp(ao * (1.0 - accumulated.roughness.b) + accumulated.roughness.g, 0.0, 1.0);
}

#endif
