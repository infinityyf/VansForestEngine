#ifndef TERRAIN_DEFERRED_COMMON_GLSL
#define TERRAIN_DEFERRED_COMMON_GLSL

#include "../Common/SurfaceClass.glsl"
#include "../Weather/SurfaceWeather.glsl"
#include "TerrainRvtSampling.glsl"
#include "TerrainHeightfieldNormal.glsl"
#include "TerrainNormalFrame.glsl"

layout(set = 1, binding = 10) uniform sampler2D terrainInteractionAlbedo;
layout(set = 1, binding = 11) uniform sampler2D terrainInteractionNormal;
#include "TerrainInteractionSurface.glsl"

layout(location = 0) out vec4 outNormal;
layout(location = 1) out vec4 outGbuffer0;
layout(location = 2) out vec4 outGbuffer1;
layout(location = 3) out vec4 outGbuffer2;
layout(location = 4) out vec2 outMotionVector;
layout(location = 5) out float outTreeLocalVisibility;

vec3 TerrainHeightfieldNormal(vec2 heightUV, vec2 heightDetailGradient)
{
    return TerrainSampleHeightfieldNormal(heightMap, heightUV, TerrainSize(),
        TerrainMaxHeight(), heightDetailGradient);
}

void TerrainWriteDeferred(
    vec2 terrainUV,
    vec3 worldPosition,
    vec4 currentClip,
    vec4 previousClip,
    vec2 heightDetailGradient,
    float shadowHeightOffset)
{
    // 在材质权重分歧之前建立导数，显式梯度保留全局 mip bias。
    float mipScale = exp2(MaterialMipBias);
    vec2 surfaceDx = dFdx(terrainUV) * mipScale;
    vec2 surfaceDy = dFdy(terrainUV) * mipScale;
    TerrainSurface surface = TerrainReadSurface(terrainUV, surfaceDx, surfaceDy);
    vec3 blendedAlbedo = surface.albedo;
    float blendedRoughness = surface.roughness;

    vec3 geometricNormal = TerrainHeightfieldNormal(terrainUV,
        heightDetailGradient + TerrainInteractionHeightGradient(worldPosition.xz));
    TerrainApplyInteraction(worldPosition.xz,blendedAlbedo,geometricNormal);

    // River coverage and the rain film are sources for the Type 2 wet-surface
    // response. Accumulated puddle water is evaluated independently below.
#ifdef VANS_NO_PCG
    float riverWetness = 0.0;
#else
    float riverWetness = clamp(PcgRiverWetness(worldPosition.xz), 0.0, 1.0);
#endif
    vec3 riverWetAlbedo = blendedAlbedo * surfaceWeatherFrame.groundResponse.x;
    float riverWetRoughness = min(blendedRoughness, surfaceWeatherFrame.groundResponse.y);
    blendedAlbedo = mix(blendedAlbedo, riverWetAlbedo, riverWetness);
    blendedRoughness = mix(blendedRoughness, riverWetRoughness, riverWetness);

    mat3 tangentFrame = TerrainCotangentFrame(geometricNormal, worldPosition, terrainUV);
    vec3 finalNormal = normalize(tangentFrame * surface.tangentNormal);
    float puddleAmount = 0.0;
    SurfaceWeatherApplyGround(blendedAlbedo, blendedRoughness, finalNormal,
        geometricNormal, tangentFrame, worldPosition.xz,
        SurfaceWeatherWetFilmBit | SurfaceWeatherPuddleBit | SurfaceWeatherRippleBit,
        puddleAmount);

    // Terrain uses the otherwise-unused normal alpha to carry accumulated
    // water to the deferred dielectric F0 selection. GBuffer1.w remains the
    // existing terrain sentinel, so no other PBR material is affected.
    outNormal = vec4(finalNormal, puddleAmount);
    outGbuffer0 = vec4(blendedAlbedo, blendedRoughness);
    // 材质微遮蔽下限不改变 GTAO 的接触遮蔽，也不修改直接光或 GI 强度。
    outGbuffer1 = PackTerrainMaterial(max(surface.ao, terrainMaterialParams.ambientOcclusionFloor), shadowHeightOffset);
    float linearDepth = (ViewMatrix * vec4(worldPosition, 1.0)).z;
    outGbuffer2 = vec4(worldPosition, -linearDepth);
    outTreeLocalVisibility=1.0;
    outMotionVector = VansMotionVectorFromClip(currentClip, previousClip);
}

#endif
