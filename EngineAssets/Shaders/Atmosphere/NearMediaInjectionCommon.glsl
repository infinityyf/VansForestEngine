#include "../Common/Common.glsl"
#include "../Common/CameraData.glsl"
#include "../Common/FogVolumeCommon.glsl"
#include "AtmosphereViewCommon.glsl"
#include "NearMediaDepthCommon.glsl"
#include "NearMediaTemporalCommon.glsl"

layout(local_size_x = 4, local_size_y = 4, local_size_z = 4) in;
#include "NearMediaParams.glsl"
layout(set = 1, binding = 19, rgba16f) uniform writeonly image3D nearMediaScatteringExtinction;
layout(set = 1, binding = 20, rgba16f) uniform writeonly image3D nearMediaLightingPhaseCloud;
layout(set = 1, binding = 21, rgba16f) uniform writeonly image3D nearMediaEmissiveWeight;

#include "LocalFogVolume.glsl"
#include "../Smoke/VolumeSampling.glsl"
layout(set = 1, binding = 8, std430) readonly buffer LocalFogTileMasks
{
    uvec2 masks[];
} uLocalFogTileMasks;

// 所有近场介质提供者只构造光学属性；这里不允许读取或计算任何光源。
struct NearMediaMediumSample
{
    vec3 scatteringAlbedo;
    float extinctionPerMeter;
    vec3 emissivePerMeter;
    float anisotropy;
    float directLightingScale;
    float skyLightingScale;
    float receiveCloudShadows;
    float castsSmokeShadow;
};

struct NearMediaMaterialAccumulation
{
    // RGB: sigmaS，A: sigmaT。
    vec4 scatteringExtinction;
    // 以散射亮度加权的 direct、sky、phase g、receiveCloudShadows 分子。
    vec4 lightingPhaseCloud;
    // RGB: 单位长度自发光，A: 已送入烟影的 sigmaT，供灯光追踪去重。
    vec4 emissiveWeight;
};

float AccumulateNearMediaMaterial(
    inout NearMediaMaterialAccumulation accumulation,
    NearMediaMediumSample medium,
    float weight)
{
    float sigmaT = max(medium.extinctionPerMeter, 0.0) * weight;
    if (sigmaT <= 1.0e-7 && !any(greaterThan(medium.emissivePerMeter, vec3(0.0))))
        return 0.0;

    vec3 sigmaS = clamp(medium.scatteringAlbedo,
        vec3(0.0), vec3(1.0)) * sigmaT;
    float scatteringWeight = dot(sigmaS,
        vec3(0.2126, 0.7152, 0.0722));
    vec3 emissive = max(medium.emissivePerMeter, vec3(0.0)) * weight;

    accumulation.scatteringExtinction += vec4(sigmaS, sigmaT);
    accumulation.lightingPhaseCloud += scatteringWeight * vec4(
        max(medium.directLightingScale, 0.0),
        max(medium.skyLightingScale, 0.0),
        clamp(medium.anisotropy, -0.98, 0.98),
        medium.receiveCloudShadows > 0.5 ? 1.0 : 0.0);
    accumulation.emissiveWeight += vec4(emissive, sigmaT * medium.castsSmokeShadow);
    return sigmaT + dot(emissive, vec3(0.2126, 0.7152, 0.0722));
}

#if VANS_NEAR_MEDIA_WITH_VOLUMETRIC_PARTICLES
#include "VolumetricParticleMediumProvider.glsl"
#endif

void main()
{
    ivec3 voxel = ivec3(gl_GlobalInvocationID.xyz);
    ivec3 gridSize = imageSize(nearMediaScatteringExtinction);
    if (any(greaterThanEqual(voxel, gridSize)))
        return;

    float nearViewDepth = uLocalMedia.depthRangeAndGrid.x;
    float farViewDepth = uLocalMedia.depthRangeAndGrid.y;
    float slicePower = uLocalMedia.sliceHistoryAndJitter.x;
    vec2 uv = (vec2(voxel.xy) + 0.5) / vec2(gridSize.xy);
    vec3 rayDirection = AtmosphereWorldDirectionFromUv(uv);
    float sliceStartViewDepth = NearMediaSliceViewDepth(float(voxel.z),
        nearViewDepth, farViewDepth, float(gridSize.z), slicePower);
    float sliceEndViewDepth = NearMediaSliceViewDepth(float(voxel.z) + 1.0,
        nearViewDepth, farViewDepth, float(gridSize.z), slicePower);
    float sliceStartDistance = NearMediaRayDistanceFromViewDepth(
        rayDirection, sliceStartViewDepth);
    float sliceEndDistance = NearMediaRayDistanceFromViewDepth(
        rayDirection, sliceEndViewDepth);
    float sliceThickness = max(sliceEndDistance - sliceStartDistance, 1.0e-6);

#if VANS_NEAR_MEDIA_WITH_VOLUMETRIC_PARTICLES
    vec2 froxelHalfUv = 0.5 / vec2(gridSize.xy);
    vec3 cornerRay0 = AtmosphereWorldDirectionFromUv(clamp(
        uv + vec2(-froxelHalfUv.x, -froxelHalfUv.y),
        vec2(0.0), vec2(1.0)));
    vec3 cornerRay1 = AtmosphereWorldDirectionFromUv(clamp(
        uv + vec2( froxelHalfUv.x, -froxelHalfUv.y),
        vec2(0.0), vec2(1.0)));
    vec3 cornerRay2 = AtmosphereWorldDirectionFromUv(clamp(
        uv + vec2(-froxelHalfUv.x,  froxelHalfUv.y),
        vec2(0.0), vec2(1.0)));
    vec3 cornerRay3 = AtmosphereWorldDirectionFromUv(clamp(
        uv + vec2( froxelHalfUv.x,  froxelHalfUv.y),
        vec2(0.0), vec2(1.0)));
    float froxelFootprintRadius = max(max(
        length((cornerRay0 - rayDirection) * sliceEndDistance),
        length((cornerRay1 - rayDirection) * sliceEndDistance)), max(
        length((cornerRay2 - rayDirection) * sliceEndDistance),
        length((cornerRay3 - rayDirection) * sliceEndDistance)));
#endif

    float subFroxelJitter = uLocalMedia.sliceHistoryAndJitter.w > 0.5
        ? NearMediaSubFroxelJitter(
            uvec2(voxel.xy), uint(max(FrameIndex, 0.0)))
        : 0.5;
    NearMediaMaterialAccumulation current;
    current.scatteringExtinction = vec4(0.0);
    current.lightingPhaseCloud = vec4(0.0);
    current.emissiveWeight = vec4(0.0);
    float particleActivity = 0.0;

    // Visit the two 32-bit words in upload order, including tiles with all 64 volumes.
    uvec2 mask = uLocalFogTileMasks.masks[voxel.y * gridSize.x + voxel.x];
    while (any(notEqual(mask, uvec2(0u))))
    {
        uint word = mask.x != 0u ? 0u : 1u;
        uint volumeIndex = word * 32u + uint(findLSB(mask[word]));
        mask[word] &= mask[word] - 1u;
        LocalFogVolume volume = uLocalFogVolumes.volumes[volumeIndex];

        float overlapStartDistance;
        float overlapEndDistance;
        if (!IntersectLocalFogSliceSegment(volume, cameraPosition.xyz, rayDirection,
            sliceStartDistance, sliceEndDistance,
            overlapStartDistance, overlapEndDistance))
        {
            continue;
        }
        float overlapDistance = overlapEndDistance - overlapStartDistance;
        float overlapFraction = clamp(overlapDistance / sliceThickness, 0.0, 1.0);
        float sampleDistance = mix(overlapStartDistance,
            overlapEndDistance, subFroxelJitter);
        vec3 sampleWorldPosition = cameraPosition.xyz +
            rayDirection * sampleDistance;
        vec3 localPosition =
            (volume.worldToLocal * vec4(sampleWorldPosition, 1.0)).xyz;
        float baseWeight = overlapFraction * LocalFogSmokeWeight(volume, localPosition, sampleDistance);
        if (baseWeight <= 1.0e-7)
            continue;

        float densityFactor = 1.0;
        uint densityFieldFlags = volume.fieldHandlesAndFlags.w;
        if ((densityFieldFlags &
            (LOCAL_FOG_SHAPE_ENABLED | LOCAL_FOG_DETAIL_ENABLED)) != 0u)
        {
            vec2 froxelUvStep = 1.0 / vec2(gridSize.xy);
            vec2 neighborUvX = uv + vec2(
                voxel.x + 1 < gridSize.x ? froxelUvStep.x : -froxelUvStep.x,
                0.0);
            vec2 neighborUvY = uv + vec2(
                0.0,
                voxel.y + 1 < gridSize.y ? froxelUvStep.y : -froxelUvStep.y);
            vec3 worldFootprintX = cameraPosition.xyz +
                AtmosphereWorldDirectionFromUv(neighborUvX) * sampleDistance -
                sampleWorldPosition;
            vec3 worldFootprintY = cameraPosition.xyz +
                AtmosphereWorldDirectionFromUv(neighborUvY) * sampleDistance -
                sampleWorldPosition;
            vec3 worldFootprintZ = rayDirection * overlapDistance;
            vec2 dimensionsMetersXZ = max(
                volume.dimensionsAndEdgeFade.xz, vec2(1.0e-4));
            vec2 localXZFootprintMeters =
                abs((volume.worldToLocal * vec4(worldFootprintX, 0.0)).xz) *
                    dimensionsMetersXZ +
                abs((volume.worldToLocal * vec4(worldFootprintY, 0.0)).xz) *
                    dimensionsMetersXZ +
                abs((volume.worldToLocal * vec4(worldFootprintZ, 0.0)).xz) *
                    dimensionsMetersXZ;
            densityFactor = EvaluateLocalFogDensityFactor(
                volume, localPosition, localXZFootprintMeters);
        }

        NearMediaMediumSample medium;
        medium.scatteringAlbedo = volume.scatteringAlbedo.rgb;
        medium.extinctionPerMeter =
            volume.extinctionAnisotropyCloudPadding.x;
        medium.emissivePerMeter = volume.emissivePerMeter.rgb;
        medium.anisotropy = volume.extinctionAnisotropyCloudPadding.y;
        medium.directLightingScale = volume.lightingAndDistanceFade.x;
        medium.skyLightingScale = volume.lightingAndDistanceFade.y;
        medium.receiveCloudShadows =
            volume.extinctionAnisotropyCloudPadding.z;
        medium.castsSmokeShadow = volume.extinctionAnisotropyCloudPadding.w;
        AccumulateNearMediaMaterial(current, medium,
            baseWeight * densityFactor);
    }

#if VANS_NEAR_MEDIA_WITH_VOLUMETRIC_PARTICLES
    particleActivity = InjectVolumetricParticleMedium(
        current, voxel, gridSize, rayDirection,
        sliceStartDistance, sliceEndDistance, sliceThickness,
        froxelFootprintRadius);
    // 该体积只记录粒子介质变化，用于粒子专用的 history 降权。
    imageStore(currentParticleActivity, voxel,
        vec4(particleActivity, 0.0, 0.0, 0.0));
#endif

    if (svt.counts.y!=0u)
    for (uint i=0u;i<svt.counts.x;++i)
    {
        VolumeInstance v=svt.items[i];
        if (v.grid.w==0u) continue;
        float lo=sliceStartDistance, hi=sliceEndDistance;
        if (!VolumeSegment(v.toLocal,cameraPosition.xyz,rayDirection,lo,hi)) continue;
        vec3 pos=cameraPosition.xyz+rayDirection*mix(lo,hi,.5);
        vec2 channels=VolumeChannels(v,(v.toLocal*vec4(pos,1)).xyz);
        NearMediaMediumSample sampleData;
        sampleData.scatteringAlbedo=v.albedoExtinction.rgb;
        sampleData.extinctionPerMeter=channels.x*v.albedoExtinction.w;
        sampleData.emissivePerMeter=VolumeEmission(v,channels.y);
        sampleData.anisotropy=v.optics.y;
        sampleData.directLightingScale=1.0;
        sampleData.skyLightingScale=1.0;
        sampleData.receiveCloudShadows=1.0;
        sampleData.castsSmokeShadow=v.optics.w;
        AccumulateNearMediaMaterial(current,sampleData,(hi-lo)/sliceThickness);
    }

    imageStore(nearMediaScatteringExtinction, voxel,
        current.scatteringExtinction);
    imageStore(nearMediaLightingPhaseCloud, voxel,
        current.lightingPhaseCloud);
    imageStore(nearMediaEmissiveWeight, voxel,
        current.emissiveWeight);
}
