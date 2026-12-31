#include "../Common/Common.glsl"
#include "../Common/CameraData.glsl"
#include "../Common/TileLightData.glsl"
#define PUNCTUAL_SHADOW_CONSUMER_FOG 1
#define VANS_WORLD_SHADOW_RECEIVER
#include "../Lights/LightsData.glsl"
#include "../Smoke/SmokeShadow.glsl"
#include "../Lighting/RectLightGeometry.glsl"
#include "../Lighting/RectLightVolume.glsl"
#include "AtmosphereCommon.glsl"
#include "NearMediaLightingEnvironment.glsl"
#include "AtmosphereViewCommon.glsl"
#include "NearMediaDepthCommon.glsl"
#include "NearMediaTemporalCommon.glsl"
layout(set = 1, binding = 3) uniform sampler2DArray localMediaCascadeShadow;
layout(set = 1, binding = 4) uniform sampler2DShadow localMediaPunctualShadow[PUNCTUAL_SHADOW_ATLAS_COUNT];
layout(set = 1, binding = 22) uniform sampler3D nearMediaExtinctionSampler;
layout(set = 1, binding = 23) uniform sampler3D nearMediaCasterSampler;

const int NEAR_MEDIA_MAX_LIGHT_TRANSMITTANCE_SAMPLES = 32;

float NearMediaPhase(float cosTheta, float anisotropy)
{
    float g = clamp(anisotropy, -0.98, 0.98);
    float g2 = g * g;
    float denominator = max(1.0 + g2 - 2.0 * g * cosTheta, 1.0e-5);
    return (1.0 - g2) / (4.0 * PI * pow(denominator, 1.5));
}

float SampleDirectionalGeometryShadow(vec3 worldPosition, vec3 lightDirection)
{
    float viewDepth = abs((ViewMatrix * vec4(worldPosition, 1.0)).z);
    return SampleCascadeShadow(worldPosition, lightDirection,
        localMediaCascadeShadow, viewDepth);
}

float SampleNearMediaExtinction(vec3 worldPosition, float covered, out bool insideVolume)
{
    vec4 uvw = NearMediaCurrentUVW(worldPosition,
        uLocalMedia.depthRangeAndGrid.x,
        uLocalMedia.depthRangeAndGrid.y,
        uLocalMedia.sliceHistoryAndJitter.x);
    ivec3 volumeSize = textureSize(nearMediaExtinctionSampler, 0);
    vec3 halfTexel = 0.5 / vec3(volumeSize);
    insideVolume = uvw.w > 0.5 &&
        all(greaterThanEqual(uvw.xyz, halfTexel)) &&
        all(lessThanEqual(uvw.xyz, vec3(1.0) - halfTexel));
    if (!insideVolume)
        return 0.0;
    float extinction = textureLod(nearMediaExtinctionSampler, uvw.xyz, 0.0).a;
    // 只有选中且落在灯光映射内的消光才由矩查询接管，普通雾和未分配的灯继续追踪。
    if (covered > 0.0)
        extinction -= covered * textureLod(nearMediaCasterSampler, uvw.xyz, 0.0).a;
    return max(extinction, 0.0);
}

// 在统一 NearMedia extinction 场中计算光源到 froxel 的 Beer-Lambert
// 透射。二次分布把更多样本放在当前 froxel 附近，稳定厚介质的暗面，
// 同时让固定样本数仍能覆盖较远遮挡体。
float NearMediaLightTransmittance(
    vec3 worldPosition,
    vec3 directionToLight,
    float distanceToLight, float covered)
{
    int sampleCount = clamp(
        int(uLocalMedia.lightTransmittance.x + 0.5),
        1, NEAR_MEDIA_MAX_LIGHT_TRANSMITTANCE_SAMPLES);
    float traceDistance = min(max(distanceToLight, 0.0),
        max(uLocalMedia.lightTransmittance.y, 0.0));
    if (traceDistance <= 1.0e-4)
        return 1.0;

    float opticalDepth = 0.0;
    float previousDistance = 0.0;
    for (int sampleIndex = 0; sampleIndex < sampleCount; ++sampleIndex)
    {
        float normalizedEnd = float(sampleIndex + 1) / float(sampleCount);
        float segmentEnd = traceDistance * normalizedEnd * normalizedEnd;
        float segmentLength = segmentEnd - previousDistance;
        float sampleDistance = previousDistance + 0.5 * segmentLength;
        bool insideVolume = false;
        float sigmaT = SampleNearMediaExtinction(
            worldPosition + directionToLight * sampleDistance,
            covered, insideVolume);
        if (!insideVolume)
            break;
        opticalDepth += sigmaT * segmentLength;
        if (opticalDepth >= 12.0)
            return exp(-12.0);
        previousDistance = segmentEnd;
    }
    return exp(-opticalDepth);
}

vec3 EvaluatePunctualLighting(vec3 worldPosition, vec3 outgoingDirection,
    TileLightHeader tileHeader, float anisotropy)
{
    vec3 lighting = vec3(0.0);
    for (uint type = 0u; type < LOCAL_LIGHT_TYPE_COUNT; ++type)
    {
        TileLightIterator item = type == 0u ? GetTilePointLights(tileHeader) :
            (type == 1u ? GetTileSpotLights(tileHeader) : GetTileRectLights(tileHeader));
        while (AdvanceTileLight(item))
        {
            int i = int(item.lightIndex);
            vec3 center, color;
            float intensity, radius;
            if (type == 0u)
            {
                PointLightData light = GetPointLight(i);
                center = light.position.xyz;
                color = light.color.rgb;
                intensity = light.intensity;
                radius = light.radius;
            }
            else if (type == 1u)
            {
                SpotLightData light = GetSpotLight(i);
                center = light.position.xyz;
                color = light.color.rgb;
                intensity = light.intensity;
                radius = light.radius;
            }
            else
            {
                RectLightData light = GetRectLight(i);
                center = light.position_halfW.xyz;
                color = light.color_twoSided.rgb;
                intensity = light.up_intensity.w;
                radius = light.right_range.w;
            }
            if (intensity == 0.0) continue;
            vec3 delta = center - worldPosition;
            float distanceToLight = length(delta);
            if (distanceToLight <= 1.0e-4 || distanceToLight >= radius) continue;
            vec3 direction = delta / distanceToLight;
            float attenuation = 1.0 - distanceToLight / radius;
            if (type == 0u) attenuation *= attenuation;
            else if (type == 1u)
            {
                SpotLightData light = GetSpotLight(i);
                float cone = smoothstep(cos(light.outerConeAngle), cos(light.innerConeAngle),
                    dot(normalize(light.direction.xyz), direction));
                if (cone <= 0.0) continue;
                attenuation *= attenuation * cone;
            }
            else
            {
                float solidAngle = RectLightSolidAngle(GetRectLight(i), worldPosition);
                if (solidAngle <= 0.0) continue;
                attenuation = RectLightRangeWindow(distanceToLight * distanceToLight, radius) * solidAngle;
            }
            attenuation *= SamplePunctualShadowAtlas(worldPosition, vec3(0.0), normalize(delta),
                localMediaPunctualShadow, type, i, 0);
            if (attenuation == 0.0) continue;
            float covered;
            attenuation *= SmokeLocalVisibility(worldPosition,type,i,covered);
            attenuation *= NearMediaLightTransmittance(worldPosition, direction, distanceToLight, covered);
            lighting += color * intensity * attenuation * NearMediaPhase(dot(outgoingDirection, direction), anisotropy);
        }
    }
    return lighting;
}

vec3 MediaSourceRadiance(vec3 worldPosition,vec3 outgoingDirection,vec2 uv,float anisotropy,
    float receiveCloudShadows,float directLightingScale,float skyLightingScale)
{
    uint tileGridWidth =
        (uint(ScreenParams.x) + uint(TILE_LIGHT_TILE_SIZE) - 1u) /
        uint(TILE_LIGHT_TILE_SIZE);
    uint tileGridHeight =
        (uint(ScreenParams.y) + uint(TILE_LIGHT_TILE_SIZE) - 1u) /
        uint(TILE_LIGHT_TILE_SIZE);
    uint tileX = min(uint(uv.x * float(tileGridWidth)), tileGridWidth - 1u);
    uint tileY = min(uint(uv.y * float(tileGridHeight)), tileGridHeight - 1u);
    TileLightHeader tileHeader = tileLightHeaders[tileY * tileGridWidth + tileX];

    vec3 lightDirection = normalize(uDirectionLight.direction.xyz);
    vec3 directionalIrradiance =
        uDirectionLight.color.rgb * uDirectionLight.intensity;
    float geometryVisibility = SampleDirectionalGeometryShadow(
        worldPosition, lightDirection);
    float covered;
    float smokeVisibility = SmokeSunVisibility(worldPosition, covered);
    float mediumVisibility = geometryVisibility == 0.0 ? 1.0 :
        NearMediaLightTransmittance(worldPosition, lightDirection, uLocalMedia.lightTransmittance.y, covered);
    vec3 rawCloudVisibility = SampleAtmosphereCloudShadow(
        worldPosition - cameraPosition.xyz);
    vec3 cloudVisibility = mix(vec3(1.0),
        mix(vec3(1.0), rawCloudVisibility,
            AtmosphereCloudShadowStrength()),
        receiveCloudShadows);
    vec3 directional = directionalIrradiance * geometryVisibility * smokeVisibility *
        mediumVisibility * cloudVisibility * NearMediaPhase(
            dot(outgoingDirection, lightDirection), anisotropy);

    vec3 punctual = EvaluatePunctualLighting(
        worldPosition, outgoingDirection, tileHeader, anisotropy);
    vec3 ambientCloudVisibility = mix(vec3(1.0), rawCloudVisibility,
        AtmosphereCloudAmbientOcclusionStrength());
    vec3 celestialIrradiance;
    bool hasCelestialEnvironment =
        AtmospherePreparedLightCelestialIrradiance(
            lightDirection, celestialIrradiance);
    vec3 skyEnvironment = hasCelestialEnvironment
        ? celestialIrradiance * SampleAtmosphereMultipleScattering(
            worldPosition - cameraPosition.xyz, lightDirection) *
            ambientCloudVisibility
        : NearMediaSkyFallbackIrradiance();

    return (directional+punctual)*directLightingScale+skyEnvironment*skyLightingScale;
}
