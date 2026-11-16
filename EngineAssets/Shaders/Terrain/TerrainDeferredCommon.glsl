#ifndef TERRAIN_DEFERRED_COMMON_GLSL
#define TERRAIN_DEFERRED_COMMON_GLSL

#include "../Weather/SurfaceWeather.glsl"
#include "TerrainRvtSampling.glsl"
#include "TerrainHeightfieldNormal.glsl"
#include "TerrainNormalFrame.glsl"

layout(set = 1, binding = 10) uniform sampler2D terrainInteractionAlbedo;
layout(set = 1, binding = 11) uniform sampler2D terrainInteractionNormal;

layout(location = 0) out vec4 outNormal;
layout(location = 1) out vec4 outGbuffer0;
layout(location = 2) out vec4 outGbuffer1;
layout(location = 3) out vec4 outGbuffer2;
layout(location = 4) out vec2 outMotionVector;
layout(location = 5) out float outTreeLocalVisibility;
layout(location = 6) out float outTerrainShadowHeightOffset;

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
    // 交互输出改变表面基底，原有 Terrain 材质切线法线仍在此基底上保留。
    // 当高度和法线由同一表面产生时，覆盖目标基底而非重复叠加同一高度梯度。
    if (terrainInteraction.channels.x!=0u || terrainInteraction.channels.y!=0u)
    {
        vec2 interactionUV; float coverage=TerrainInteractionCoverage(worldPosition.xz,interactionUV);
        if (coverage>0)
        {
            if (terrainInteraction.channels.x!=0u)
            {
                vec4 albedo=textureLod(terrainInteractionAlbedo,interactionUV,0);
                float alpha=clamp(albedo.a,0,1);
                if (alpha>1e-6)
                    blendedAlbedo=mix(blendedAlbedo,albedo.rgb/alpha,alpha*coverage*terrainInteraction.response.x);
            }
            if (terrainInteraction.channels.y!=0u)
            {
                vec4 normal=textureLod(terrainInteractionNormal,interactionUV,0);
                float alpha=clamp(normal.a,0,1);
                vec3 decoded=alpha>1e-6?normal.xyz/alpha*2-1:vec3(0);
                if (dot(decoded,decoded)>1e-8)
                    geometricNormal=normalize(mix(geometricNormal,normalize(decoded),
                        alpha*coverage*terrainInteraction.response.y));
            }
        }
    }

    // River coverage and the rain film are sources for the Type 2 wet-surface
    // response. Accumulated puddle water is evaluated independently below.
    float riverWetness = clamp(PcgRiverWetness(worldPosition.xz), 0.0, 1.0);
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
    outGbuffer1 = vec4(0.0, max(surface.ao, terrainMaterialParams.ambientOcclusionFloor), float(MATERIAL_ID_PBR), -1024.0);
    float linearDepth = (ViewMatrix * vec4(worldPosition, 1.0)).z;
    outGbuffer2 = vec4(worldPosition, -linearDepth);
    outTreeLocalVisibility=1.0;
    outTerrainShadowHeightOffset = shadowHeightOffset;
    outMotionVector = VansMotionVectorFromClip(currentClip, previousClip);
}

#endif
