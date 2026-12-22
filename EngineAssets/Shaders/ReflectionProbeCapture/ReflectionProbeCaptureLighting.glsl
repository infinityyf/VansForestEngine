#ifndef VANS_REFLECTION_CAPTURE_LIGHTING_GLSL
#define VANS_REFLECTION_CAPTURE_LIGHTING_GLSL

#include "ReflectionProbeCaptureCamera.glsl"
#include "../Common/Common.glsl"
#include "../GI/GIRegionCapacity.h"
#include "../SkyLighting/SkyLighting.glsl"
#include "../GI/GIProbeStateData.glsl"
#include "ReflectionProbePunctual.glsl"
#include "ReflectionProbeSun.glsl"

layout(set = REFLECTION_CAPTURE_SET, binding = 12) uniform sampler2D captureLTC1;
layout(set = REFLECTION_CAPTURE_SET, binding = 13) uniform sampler2D captureLTC2;
vec2 CaptureLTCCoords(float NoV, float roughness)
{
    return vec2(clamp(roughness, 0.0, 1.0), sqrt(clamp(1.0 - NoV, 0.0, 1.0))) * (63.0 / 64.0) + (0.5 / 64.0);
}
vec4 CaptureLTCMatrix(float NoV, float roughness) { return texture(captureLTC1, CaptureLTCCoords(NoV, roughness)); }
vec4 CaptureLTCAmp(float NoV, float roughness) { return texture(captureLTC2, CaptureLTCCoords(NoV, roughness)); }
#define LTC_SampleMatrix CaptureLTCMatrix
#define LTC_SampleAmp CaptureLTCAmp
#define RECT_LIGHT_EMISSIVE_ENABLED
#define rectLightEmissive captureRectEmission
#include "../Lighting/RectLightLTC.glsl"
#undef rectLightEmissive
#undef RECT_LIGHT_EMISSIVE_ENABLED
#undef LTC_SampleAmp
#undef LTC_SampleMatrix


layout(set = REFLECTION_CAPTURE_SET, binding = 3) uniform samplerCube skyDiffuseEnvironment;
layout(set = REFLECTION_CAPTURE_SET, binding = 4) uniform sampler2DArray giIrradianceAtlas[GI_MAX_REGION_COUNT];
layout(set = REFLECTION_CAPTURE_SET, binding = 5) uniform sampler2DArray giVisibilityAtlas[GI_MAX_REGION_COUNT];
layout(set = REFLECTION_CAPTURE_SET, binding = 6, std430) readonly buffer ProbeStateBuffer
{
    GIProbeState states[];
} giProbeStates[GI_MAX_REGION_COUNT];

#define GI_LOAD_PROBE_STATE_AT_ADDRESS(regionIndex, probeLinearIndex) giProbeStates[nonuniformEXT(regionIndex)].states[probeLinearIndex]
#define GI_LAYOUT_SET REFLECTION_CAPTURE_SET
#define GI_LAYOUT_BINDING 7
#include "../GI/GIProbeLayoutData.glsl"
#include "../GI/GIProbeCommon.glsl"

vec4 SampleCaptureGIRegion(uint region, vec3 position, GIReceiverNormals normal, float biasScale)
{
    GIProbeLighting sampleValue = GI_SampleProbeIrradianceAtlasVisible(region,
        ivec3(GI_LayoutRegionWord(region, 2u).xyz),
        giIrradianceAtlas[nonuniformEXT(region)], giVisibilityAtlas[nonuniformEXT(region)],
        position, normal, GI_LayoutRegionMin(region).xyz, GI_LayoutRegionSize(region).xyz,
        GI_LayoutRegionSize(region).w * biasScale, 0.0);
    return vec4(sampleValue.irradiance, sampleValue.published);
}

// 反射采集与屏幕接收共享同一混合规则，规则网格也必须查询所有区域。
#define GI_BLEND_REGION_COUNT GI_LayoutRegionCount()
#define GI_BLEND_REGION_MIN(region) GI_LayoutRegionMin(region).xyz
#define GI_BLEND_REGION_SIZE(region) GI_LayoutRegionSize(region).xyz
#define GI_BLEND_REGION_FADE(region) GI_LayoutRegionTrace(region).y
#define GI_BLEND_REGION_PRIORITY(region) GI_LayoutRegionTrace(region).z
#define GI_SAMPLE_REGION SampleCaptureGIRegion
#define GI_SAMPLE_SKY(N) max(SampleSkyDiffuseIrradiance(skyDiffuseEnvironment, N) / PI, vec3(0.0))
#include "../GI/GIRegionBlend.glsl"

vec3 SampleIndirectDiffuseRadiance(vec3 worldPosition, vec3 normal)
{ return GI_BlendRegionLighting(worldPosition, GIReceiverNormals(normal, normal), 1.0); }

float DistributionGGX(vec3 N, vec3 H, float roughness)
{
    float a = roughness * roughness;
    float a2 = a * a;
    float NoH = max(dot(N, H), 0.0);
    float d = NoH * NoH * (a2 - 1.0) + 1.0;
    return a2 / max(PI * d * d, 1e-6);
}

float GeometrySchlickGGX(float NoX, float roughness)
{
    float r = roughness + 1.0;
    float k = r * r * 0.125;
    return NoX / max(NoX * (1.0 - k) + k, 1e-6);
}

vec3 FresnelSchlick(float cosTheta, vec3 F0)
{
    return F0 + (1.0 - F0) * pow(1.0 - cosTheta, 5.0);
}

vec3 FresnelSchlickRoughness(float cosTheta, vec3 F0, float roughness)
{
    return F0 + (max(vec3(1.0 - roughness), F0) - F0) *
        pow(1.0 - cosTheta, 5.0);
}

vec3 CaptureDirectBRDF(vec3 baseColor, vec3 F0, float roughness, float metallic, vec3 N, vec3 V, vec3 L,
    float specularScale)
{
    float NoL = max(dot(N, L), 0.0);
    float NoV = max(dot(N, V), 0.0);
    if (NoL <= 0.0 || NoV <= 0.0) return vec3(0.0);
    vec3 H = normalize(V + L);
    vec3 F = FresnelSchlick(max(dot(H, V), 0.0), F0);
    float D = DistributionGGX(N, H, roughness);
    float G = GeometrySchlickGGX(NoV, roughness) * GeometrySchlickGGX(NoL, roughness);
    vec3 specular = D * G * F / max(4.0 * NoV * NoL, 1e-5);
    vec3 diffuse = (vec3(1.0) - F) * (1.0 - metallic) * baseColor / PI;
    return (diffuse + specular * specularScale) * NoL;
}

struct CaptureFoliage
{
    vec3 transmission;
    float wrap;
    float scatterRoughness;
    float specularScale;
    bool enabled;
};

vec3 CaptureFoliageBacklight(CaptureFoliage foliage, vec3 N, vec3 V, vec3 L)
{
    if (!foliage.enabled) return vec3(0.0);
    float wrap = clamp(foliage.wrap, 0.0, 0.9);
    float wrapNoL = clamp((-dot(N, L) + wrap) / ((1.0 + wrap) * (1.0 + wrap)), 0.0, 1.0);
    float x = clamp(-dot(V, L), 0.0, 1.0);
    float roughness = max(foliage.scatterRoughness, 0.05);
    float a2 = roughness * roughness;
    float d = (x * a2 - x) * x + 1.0;
    return foliage.transmission * wrapNoL * (a2 / max(PI * d * d, 1e-4));
}

vec3 ShadeCaptureSurface(vec3 worldPosition, vec3 geometricNormal, vec3 N, vec3 baseColor,
    float roughness, float metallic, float ao, float footprint, CaptureFoliage foliage, float sunVisibility, vec3 dielectricF0)
{
    vec3 V = normalize(captureCamera.position.xyz - worldPosition);
#ifdef VANS_NO_FOLIAGE_TRANSMISSION
    foliage = CaptureFoliage(vec3(0.0), 0.0, 1.0, 1.0, false);
#endif
    vec3 frontNormal = foliage.enabled && dot(N, V) < 0.0 ? -N : N;
    vec3 F0 = mix(dielectricF0, baseColor, metallic);
    vec3 Fambient = FresnelSchlickRoughness(max(dot(frontNormal, V), 0.0), F0, roughness);
    vec3 indirectKd = (vec3(1.0) - Fambient) * (1.0 - metallic);
    vec3 indirect = indirectKd * baseColor * SampleIndirectDiffuseRadiance(worldPosition, frontNormal);
    vec3 direct = vec3(0.0);

    if (captureSun.directionIntensity.w > 0.0)
    {
        vec3 L = captureSun.directionIntensity.xyz;
        vec3 radiance = captureSun.color.rgb * captureSun.directionIntensity.w;
        vec3 directBRDF = CaptureDirectBRDF(baseColor, F0, roughness, metallic, frontNormal, V, L, foliage.specularScale);
        direct = (directBRDF + CaptureFoliageBacklight(foliage, N, V, L)) * radiance *
            (DirectionalShadow(worldPosition, geometricNormal) * sunVisibility);
    }
    for (int i = 0; i < capturePunctual.info.x; ++i)
    {
        vec3 L;
        vec3 radiance = CapturePunctualRadiance(i, worldPosition, frontNormal, geometricNormal, footprint, foliage.enabled, L);
        if (!any(greaterThan(radiance, vec3(0.0)))) continue;
        vec3 directBRDF = CaptureDirectBRDF(baseColor, F0, roughness, metallic, frontNormal, V, L, foliage.specularScale);
        direct += (directBRDF + CaptureFoliageBacklight(foliage, N, V, L)) * radiance;
    }

#ifndef VANS_NO_RECT_LIGHT
    for (int i = 0; i < capturePunctual.info.w; ++i)
    {
        CaptureRectLight source = capturePunctual.rectLights[i];
        vec3 delta = source.values.position_halfW.xyz - worldPosition;
        float distanceSquared = dot(delta, delta);
        if (distanceSquared <= 1e-12 || distanceSquared >= source.values.right_range.w * source.values.right_range.w) continue;
        vec3 diffuse, specular;
        EvaluateRectLightLTC(source.values, frontNormal, V, worldPosition, roughness,
            baseColor * (1.0 - metallic), F0, diffuse, specular);
        vec3 L = delta * inversesqrt(distanceSquared);
        float visibility = SampleCaptureRectShadow(source, worldPosition, geometricNormal, L) *
            SampleLightCookie(source.indices.x, worldPosition, footprint);
        direct += (diffuse + specular * foliage.specularScale) * visibility;
        if (foliage.enabled)
            direct += foliage.transmission * CaptureRectDiffuseRadiance(i, worldPosition, -N, geometricNormal, footprint);
    }
#endif

    return direct + indirect * ao;
}

vec3 ShadeCapturePbr(vec3 worldPosition, vec3 geometricNormal, vec3 N, vec3 baseColor,
    float roughness, float metallic, float ao, float footprint, vec3 dielectricF0)
{
    return ShadeCaptureSurface(worldPosition, geometricNormal, N, baseColor, roughness, metallic, ao, footprint,
        CaptureFoliage(vec3(0.0), 0.0, 1.0, 1.0, false), 1.0, dielectricF0);
}

#endif
