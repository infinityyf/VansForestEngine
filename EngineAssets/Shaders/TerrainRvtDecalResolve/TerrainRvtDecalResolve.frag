#version 450
#extension GL_GOOGLE_include_directive : require

#include "../Decal/PcgDecalSurface.glsl"
#include "../Decal/DecalReceiverFilter.glsl"
#include "../Decal/PcgRvtDecalRoute.glsl"
#include "../Weather/SurfaceWeather.glsl"

layout(set=1, binding=0) uniform sampler2D gBuffer2Sampler;
layout(set=1, binding=1) uniform sampler2D gBuffer1Sampler;
layout(location=0) out vec4 outDecalColor;
layout(location=1) out vec4 outDecalNormal;
layout(location=2) out vec4 outDecalRoughness;

VansPcgDecalModifier VansReadPcgRvtModifier(VansPcgRvtDecalRoute route, uint row)
{
    return VansPcgDecalModifier(VansReadPcgRvtDecal(route, row),
        VansReadPcgRvtDecal(route, row + 1u), VansReadPcgRvtDecal(route, row + 2u));
}

VansPcgDecalModifier VansMixPcgRvtModifier(VansPcgDecalModifier fine, VansPcgDecalModifier coarse, float weight)
{
    return VansPcgDecalModifier(mix(fine.color, coarse.color, weight),
        mix(fine.normal, coarse.normal, weight), mix(fine.roughness, coarse.roughness, weight));
}

bool VansPcgRvtHasCoverage(VansPcgDecalModifier modifier)
{
    return any(greaterThan(vec3(modifier.color.a, modifier.normal.a, modifier.roughness.a), vec3(0.0)));
}

bool VansPcgRvtIsTerrainReceiver(vec4 receiver)
{
    return DecalReceiverMatches(DecodeDecalReceiverMaterialID(receiver.z), receiver.w, 1024.0);
}

vec3 VansPcgRvtTerrainDerivative(ivec2 pixel, ivec2 axis, vec4 surface)
{
    ivec2 size = textureSize(gBuffer2Sampler, 0);
    vec3 derivative = vec3(0.0);
    float shortestStep = 3.402823e38;
    for (int side = -1; side <= 1; side += 2)
    {
        ivec2 adjacent = pixel + side * axis;
        if (any(lessThan(adjacent, ivec2(0))) || any(greaterThanEqual(adjacent, size)))
            continue;
        vec4 neighbor = texelFetch(gBuffer2Sampler, adjacent, 0);
        vec3 step = neighbor.xyz - surface.xyz;
        float distanceSquared = dot(step, step);
        if (neighbor.w > 0.0 && distanceSquared < shortestStep &&
            VansPcgRvtIsTerrainReceiver(texelFetch(gBuffer1Sampler, adjacent, 0)))
        {
            derivative = float(side) * step;
            shortestStep = distanceSquared;
        }
    }
    return derivative;
}

void VansApplyPcgRvtRoadWeather(inout VansPcgDecalModifier road, vec3 geometricNormal, vec2 worldXZ)
{
    if (!VansPcgRvtHasCoverage(road))
        return;

    // Use the exposed, ordered road contribution once. The baked world normal
    // comes from reference terrain, and dynamic ripples use the local ground
    // frame instead of an individual spline tangent at overlapping roads.
    vec3 albedo = road.color.rgb / max(road.color.a, 1e-6);
    float roughness = road.roughness.r / max(road.roughness.a, 1e-6);
    vec3 normal = DecalSafeNormal(road.normal.rgb, geometricNormal);
    mat3 tangentFrame = VansPcgDecalTangentFrame(geometricNormal,
        vec3(1.0, 0.0, 0.0), vec3(0.0, 0.0, 1.0));
    float puddleAmount;
    SurfaceWeatherApplyGround(albedo, roughness, normal, geometricNormal, tangentFrame, worldXZ,
        SurfaceWeatherWetFilmBit | SurfaceWeatherPuddleBit | SurfaceWeatherRippleBit, puddleAmount);
    road.color.rgb = clamp(albedo, 0.0, 1.0) * road.color.a;
    road.roughness.r = clamp(roughness, 0.045, 1.0) * road.roughness.a;
    if (puddleAmount > 0.0)
        road.normal.rgb = normal * road.normal.a;
}

void main()
{
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    vec4 surface = texelFetch(gBuffer2Sampler, pixel, 0);
    float terrain = VansPcgRvtIsTerrainReceiver(texelFetch(gBuffer1Sampler, pixel, 0)) ? 1.0 : 0.0;
    vec4 dx = dFdxFine(surface);
    vec4 dy = dFdyFine(surface);
    vec2 terrainEdge = vec2(dFdxFine(terrain), dFdyFine(terrain));
    if (surface.w <= 0.0 || terrain == 0.0)
        discard;
    // Large finite depth steps are legitimate along a grazing surface.
    // Recover from a silhouette using the closer same-receiver neighbor.
    float depthStepLimit = surface.w * max(8.0 * pcgRvtDecalRoutes.domain.y, 0.02);
    vec3 terrainDx = abs(dx.w) > depthStepLimit || terrainEdge.x != 0.0
        ? VansPcgRvtTerrainDerivative(pixel, ivec2(1, 0), surface) : dx.xyz;
    vec3 terrainDy = abs(dy.w) > depthStepLimit || terrainEdge.y != 0.0
        ? VansPcgRvtTerrainDerivative(pixel, ivec2(0, 1), surface) : dy.xyz;
    VansPcgRvtDecalRoute fine;
    VansPcgRvtDecalRoute coarse;
    float coarseWeight;
    float lod = VansPcgRvtSurfaceLod(surface.w, terrainDx.xz, terrainDy.xz);
    if (!VansResolvePcgRvtDecalRoute(surface.xz, lod, fine, coarse, coarseWeight))
        discard;

    if (coarseWeight >= 1.0)
    {
        fine = coarse;
        coarseWeight = 0.0;
    }
    VansPcgDecalModifier road = VansReadPcgRvtModifier(fine, PCG_RVT_DECAL_ROAD);
    VansPcgDecalModifier material = VansReadPcgRvtModifier(fine, PCG_RVT_DECAL_MATERIAL);
    if (coarseWeight > 0.0)
    {
        road = VansMixPcgRvtModifier(road, VansReadPcgRvtModifier(coarse, PCG_RVT_DECAL_ROAD), coarseWeight);
        material = VansMixPcgRvtModifier(material, VansReadPcgRvtModifier(coarse, PCG_RVT_DECAL_MATERIAL), coarseWeight);
    }
    if (!VansPcgRvtHasCoverage(road) && !VansPcgRvtHasCoverage(material))
        discard;
    VansApplyPcgRvtRoadWeather(road, VansPcgDecalGeometricNormal(terrainDx, terrainDy), surface.xz);
    outDecalColor = road.color + material.color;
    outDecalNormal = road.normal + material.normal;
    outDecalRoughness = road.roughness + material.roughness;
    // Individual halves are rounded independently in the FP16 atlas.
    outDecalColor.a = min(outDecalColor.a, 1.0);
    outDecalNormal.a = min(outDecalNormal.a, 1.0);
    outDecalRoughness.a = min(outDecalRoughness.a, 1.0);
}
