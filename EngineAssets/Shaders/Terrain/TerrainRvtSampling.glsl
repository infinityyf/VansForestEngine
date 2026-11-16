#ifndef TERRAIN_RVT_SAMPLING_GLSL
#define TERRAIN_RVT_SAMPLING_GLSL

#include "TerrainRvtLayout.h"
#include "TerrainSurface.glsl"

layout(set = 1, binding = TERRAIN_RVT_ALBEDO_BINDING) uniform sampler2DArray terrainRvtAlbedo;
layout(set = 1, binding = TERRAIN_RVT_SURFACE_BINDING) uniform sampler2DArray terrainRvtSurface;
layout(set = 1, binding = TERRAIN_RVT_PAGE_TABLE_BINDING, std430) readonly buffer TerrainRvtPageTable
{
    // x: mip 0 页数（0 表示禁用）。y: 虚拟 mip 数。
    uvec4 layoutInfo;
    uint slots[];
} terrainRvt;

bool TerrainRvtLookup(vec2 uv, uint baseAxis, uint mip, out vec3 address)
{
    uint axis = baseAxis >> mip;
    vec2 coordinate = clamp(uv, vec2(0.0), vec2(1.0)) * float(axis);
    uvec2 tile = min(uvec2(coordinate), uvec2(axis - 1));
    uint mipOffset = (baseAxis * baseAxis - axis * axis) * 4 / 3;
    uint slot = terrainRvt.slots[mipOffset + tile.y * axis + tile.x];
    if (slot == 0u)
        return false;
    vec2 local = coordinate - vec2(tile);
    address = vec3((local * TERRAIN_RVT_PAGE_SIZE + TERRAIN_RVT_GUARD_SIZE) /
        float(TERRAIN_RVT_PAGE_EXTENT), float(slot - 1));
    return true;
}

TerrainSurface TerrainRvtRead(vec3 address)
{
    vec4 albedo = textureLod(terrainRvtAlbedo, address, 0.0);
    vec4 packed = textureLod(terrainRvtSurface, address, 0.0);
    vec3 n = packed.rgb * 2.0 - 1.0;
    vec3 normal = dot(n, n) > 1e-4 ? normalize(n) : vec3(0.0, 0.0, 1.0);
    return TerrainSurface(albedo.rgb, normal, packed.a, albedo.a);
}

TerrainSurface TerrainReadSurface(vec2 uv, vec2 uvDx, vec2 uvDy)
{
    uint baseAxis = terrainRvt.layoutInfo.x;
    if (baseAxis != 0u)
    {
        float footprint = max(length(uvDx), length(uvDy)) * float(baseAxis * TERRAIN_RVT_PAGE_SIZE);
        if (footprint >= 1.0)
        {
            uint lastMip = terrainRvt.layoutInfo.y - 1u;
            float lod = clamp(log2(footprint), 0.0, float(lastMip));
            uint mip = uint(lod);
            vec3 fineAddress;
            if (TerrainRvtLookup(uv, baseAxis, mip, fineAddress))
            {
                float blend = fract(lod);
                if (blend <= 0.001)
                    return TerrainRvtRead(fineAddress);

                vec3 coarseAddress;
                if (TerrainRvtLookup(uv, baseAxis, mip + 1u, coarseAddress))
                {
                    TerrainSurface a = TerrainRvtRead(fineAddress);
                    TerrainSurface b = TerrainRvtRead(coarseAddress);
                    vec3 n = mix(a.tangentNormal, b.tangentNormal, blend);
                    return TerrainSurface(mix(a.albedo, b.albedo, blend),
                        dot(n, n) > 1e-8 ? normalize(n) : vec3(0.0, 0.0, 1.0),
                        mix(a.roughness, b.roughness, blend), mix(a.ao, b.ao, blend));
                }
            }
            else if (fract(lod) >= 0.75)
            {
                vec3 parentAddress;
                if (TerrainRvtLookup(uv, baseAxis, mip + 1u, parentAddress))
                    return TerrainRvtRead(parentAddress);
            }
        }
    }
    return TerrainEvaluateSurface(uv, uvDx, uvDy);
}

#endif
