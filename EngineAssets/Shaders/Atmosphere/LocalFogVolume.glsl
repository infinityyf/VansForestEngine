#ifndef VANS_LOCAL_FOG_VOLUME
#define VANS_LOCAL_FOG_VOLUME
#include "../Smoke/SmokeDensity.glsl"
#include "../Smoke/VolumeIntersection.glsl"
struct LocalFogVolume
{
    mat4 worldToLocal;
    vec4 extinctionAnisotropyCloudPadding;
    vec4 dimensionsAndEdgeFade;
    vec4 scatteringAlbedo;
    vec4 emissivePerMeter;
    vec4 lightingAndDistanceFade;
    uvec4 fieldHandlesAndFlags;
    vec4 shapeTilingOffset;
    vec4 shapeRemapInfluenceLod;
    vec4 detailTilingOffset;
    vec4 detailRemapInfluenceLod;
    vec4 flowTilingOffset;
    vec4 flowSpeedDistancePhaseLod;
    vec4 flowFallbackDirectionPadding;
    vec4 noiseVelocityRoll;
};

layout(set = 1, binding = 7, std430) readonly buffer LocalFogVolumes
{
    LocalFogVolume volumes[];
} uLocalFogVolumes;

#include "LocalFogFieldSampling.glsl"
#include "LocalFogFlowAdvection.glsl"
#include "LocalFogMediumCommon.glsl"

bool IntersectLocalFogSliceSegment(
    LocalFogVolume volume,
    vec3 rayOrigin,
    vec3 rayDirection,
    float sliceStartDistance,
    float sliceEndDistance,
    out float overlapStartDistance,
    out float overlapEndDistance)
{
    overlapStartDistance=sliceStartDistance;
    overlapEndDistance=sliceEndDistance;
    return VolumeSegment(volume.worldToLocal,rayOrigin,rayDirection,overlapStartDistance,overlapEndDistance);
}

float LocalFogSmokeWeight(LocalFogVolume volume, vec3 localPosition, float sampleDistance)
{
    vec3 distanceToFaceMeters =
        (vec3(0.5) - abs(localPosition)) *
        max(volume.dimensionsAndEdgeFade.xyz, vec3(1.0e-4));
    float minimumDistanceToFace = min(min(
        distanceToFaceMeters.x, distanceToFaceMeters.y),
        distanceToFaceMeters.z);
    if (minimumDistanceToFace < 0.0)
        return 0.0;
    float edgeFadeMeters = max(volume.dimensionsAndEdgeFade.w, 0.0);
    float boxWeight = edgeFadeMeters > 0.0
        ? smoothstep(0.0, edgeFadeMeters, minimumDistanceToFace)
        : 1.0;
    float distanceWeight = 1.0 - smoothstep(
        volume.lightingAndDistanceFade.z,
        max(volume.lightingAndDistanceFade.w,
            volume.lightingAndDistanceFade.z + 1.0e-3),
        sampleDistance);
    vec2 noise = volume.flowFallbackDirectionPadding.zw;
    return boxWeight * distanceWeight * SmokeDensity(localPosition*volume.dimensionsAndEdgeFade.xyz,
        FrameTime*volume.noiseVelocityRoll, noise.x, noise.y);
}
#endif
