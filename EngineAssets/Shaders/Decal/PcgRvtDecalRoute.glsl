#ifndef VANS_PCG_RVT_DECAL_ROUTE_GLSL
#define VANS_PCG_RVT_DECAL_ROUTE_GLSL

#include "../Terrain/PcgRvtDecalLayout.h"

layout(set=1, binding=PCG_RVT_DECAL_ROUTE_BINDING, std430) readonly buffer VansPcgRvtDecalRouteBuffer
{
    vec4 domain; // size in meters, inverse focal length in render pixels, reserved
    uvec4 config; // base tile axis, published mip bitset, reserved
    vec4 pages[PCG_RVT_DECAL_CAPACITY]; // x,z, texel size, detail fade-in
    uvec2 entries[PCG_RVT_DECAL_ROUTE_CAPACITY]; // virtual key, physical slot + 1
} pcgRvtDecalRoutes;

layout(set=1, binding=PCG_RVT_DECAL_ATLAS_BINDING) uniform sampler2D pcgRvtDecalAtlas;

struct VansPcgRvtDecalRoute
{
    uint slot;
    vec2 localTexel;
};

ivec2 VansPcgRvtDecalTileOrigin(uint slot, uint row)
{
    uint tile = PCG_RVT_DECAL_ATLAS_TILE(slot, row);
    return ivec2(int(tile % PCG_RVT_DECAL_ATLAS_COLUMNS), int(tile / PCG_RVT_DECAL_ATLAS_COLUMNS)) *
        PCG_RVT_DECAL_PAGE_EXTENT;
}

vec4 VansReadPcgRvtDecal(VansPcgRvtDecalRoute route, uint row)
{
    vec2 pixel = vec2(VansPcgRvtDecalTileOrigin(route.slot, row)) + route.localTexel;
    const vec2 atlasSize = vec2(PCG_RVT_DECAL_ATLAS_COLUMNS, PCG_RVT_DECAL_ATLAS_ROWS) * PCG_RVT_DECAL_PAGE_EXTENT;
    return textureLod(pcgRvtDecalAtlas, pixel / atlasSize, 0.0);
}

uint VansPcgRvtFindPage(uint mip, uvec2 tile)
{
    const uint axis = PCG_RVT_DECAL_MAX_AXIS;
    const uint key = (mip * axis + tile.x) * axis + tile.y + 1u;
    uint hash = key ^ (key >> 16u);
    hash *= 0x7feb352du;
    hash ^= hash >> 15u;
    uint bucket = hash & (PCG_RVT_DECAL_ROUTE_CAPACITY - 1u);
    for (uint probe = 0u; probe < PCG_RVT_DECAL_ROUTE_CAPACITY; ++probe)
    {
        uvec2 entry = pcgRvtDecalRoutes.entries[bucket];
        if (entry.x == key)
            return entry.y;
        if (entry.x == 0u)
            break;
        bucket = (bucket + 1u) & (PCG_RVT_DECAL_ROUTE_CAPACITY - 1u);
    }
    return 0u;
}

uvec2 VansPcgRvtTileAtMip(vec2 uv, uint mip)
{
    uint axis = pcgRvtDecalRoutes.config.x >> mip;
    return min(uvec2(uv * float(axis)), uvec2(axis - 1u));
}

uint VansPcgRvtFindMapped(vec2 uv, uint mips, out uint mip)
{
    while (mips != 0u)
    {
        mip = uint(findLSB(mips));
        uint entry = VansPcgRvtFindPage(mip, VansPcgRvtTileAtMip(uv, mip));
        if (entry != 0u)
            return entry;
        mips &= ~(1u << mip);
    }
    return 0u;
}

VansPcgRvtDecalRoute VansPcgRvtAddress(vec2 worldXZ, uint entry)
{
    uint slot = entry - 1u;
    vec4 page = pcgRvtDecalRoutes.pages[slot];
    vec2 texel = (worldXZ - page.xy) / page.z + float(PCG_RVT_DECAL_GUARD_SIZE);
    texel = clamp(texel, vec2(0.5), vec2(float(PCG_RVT_DECAL_PAGE_EXTENT) - 0.5));
    return VansPcgRvtDecalRoute(slot, texel);
}

float VansPcgRvtEdgeFade(vec2 uv, uint mip)
{
    const float width = float(2 * PCG_RVT_DECAL_GUARD_SIZE) / float(PCG_RVT_DECAL_PAGE_SIZE);
    uint axis = pcgRvtDecalRoutes.config.x >> mip;
    uvec2 tile = VansPcgRvtTileAtMip(uv, mip);
    vec2 local = clamp(uv * float(axis) - vec2(tile), vec2(0.0), vec2(1.0));
    float distanceToEdge = width;
    // Fade only along edges where the next tile would use a fallback.
    if (local.x < width && tile.x > 0u && VansPcgRvtFindPage(mip, tile - uvec2(1u, 0u)) == 0u)
        distanceToEdge = local.x;
    if (1.0 - local.x < width && tile.x + 1u < axis && VansPcgRvtFindPage(mip, tile + uvec2(1u, 0u)) == 0u)
        distanceToEdge = min(distanceToEdge, 1.0 - local.x);
    if (local.y < width && tile.y > 0u && VansPcgRvtFindPage(mip, tile - uvec2(0u, 1u)) == 0u)
        distanceToEdge = min(distanceToEdge, local.y);
    if (1.0 - local.y < width && tile.y + 1u < axis && VansPcgRvtFindPage(mip, tile + uvec2(0u, 1u)) == 0u)
        distanceToEdge = min(distanceToEdge, 1.0 - local.y);
    return 1.0 - smoothstep(0.0, width, distanceToEdge);
}

float VansPcgRvtSurfaceLod(float depth, vec2 dx, vec2 dy)
{
    float nominalFootprint = depth * pcgRvtDecalRoutes.domain.y;
    float worldFootprint = max(nominalFootprint, max(length(dx), length(dy)));
    float texelsPerMeter = float(pcgRvtDecalRoutes.config.x * PCG_RVT_DECAL_PAGE_SIZE) /
        pcgRvtDecalRoutes.domain.x;
    float texelFootprint = max(worldFootprint * texelsPerMeter, 1.0);
    return min(log2(texelFootprint), float(findMSB(pcgRvtDecalRoutes.config.x)));
}

bool VansResolvePcgRvtDecalRoute(vec2 worldXZ, float lod, out VansPcgRvtDecalRoute fine,
    out VansPcgRvtDecalRoute coarse, out float coarseWeight)
{
    vec2 uv = worldXZ / pcgRvtDecalRoutes.domain.x + 0.5;
    if (!all(greaterThanEqual(uv, vec2(0.0))) || !all(lessThanEqual(uv, vec2(1.0))))
        return false;
    uint requestedMip = uint(floor(lod));
    uint published = pcgRvtDecalRoutes.config.y;
    uint mip;
    // Resolve each requested filter level to resident data at least as coarse.
    // A missing level must not keep high frequencies from a finer page alive.
    uint entry = VansPcgRvtFindMapped(uv, published & (~0u << requestedMip), mip);
    if (entry == 0u)
        return false;

    fine = VansPcgRvtAddress(worldXZ, entry);
    coarseWeight = 0.0;
    uint ancestors = published & (~0u << (mip + 1u));
    if (ancestors == 0u)
        return true;
    float ageFade = 1.0 - pcgRvtDecalRoutes.pages[fine.slot].w;
    float fallbackFade = max(ageFade, VansPcgRvtEdgeFade(uv, mip));
    // Trilinear weight follows the requested interval even when its upper
    // endpoint resolves to a much coarser fallback. This reaches that fallback
    // continuously before crossing the next integer LOD.
    float fractionalLod = mip == requestedMip ? fract(lod) : 0.0;
    if (max(fractionalLod, fallbackFade) <= 0.0)
        return true;
    uint parentMip;
    uint parent = VansPcgRvtFindMapped(uv, ancestors, parentMip);
    if (parent != 0u)
    {
        coarse = VansPcgRvtAddress(worldXZ, parent);
        coarseWeight = max(fallbackFade, fractionalLod);
    }
    return true;
}

#endif
