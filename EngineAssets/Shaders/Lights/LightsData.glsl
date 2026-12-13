#include "../Common/Common.glsl"
#include "LightCapacity.h"
#include "PunctualShadowOwner.h"
#include "PunctualShadowReceiver.glsl"
#define PUNCTUAL_SHADOW_ATLAS_COUNT        2u
#include "RectShadowPCSS.glsl"
#include "RectLightData.glsl"
#ifdef VANS_WORLD_SHADOW_RECEIVER
#include "WorldShadowSampling.glsl"
#endif
#ifdef VANS_SURFACE_COOKIES
#include "LightCookie.glsl"
#else
#define SampleSurfaceLightCookie(slot, positionWS) 1.0
#endif
#include "../BRDF/BRDFData.glsl"

struct DirectionLightData
{
    vec4 direction;
    vec4 color;
    float intensity;
    mat4x4 shadowMatrix[CASCADE_COUNT];
    vec4 cascadeSplits;  // view-space Z distances for each cascade boundary
    vec4 cascadeTexelSize;
    vec4 cascadeDepthScale;
    vec4 cascadeNormalBias;
    vec4 cascadeFilterRadius;
};

struct PointLightData
{
    vec4 position;
    vec4 color;
    float intensity;
    float radius;
    uint shadowMetaIndex;
    float iesProfileIndex;
};

struct SpotLightData
{
    vec4 position;
    vec4 direction;
    vec4 color;
    float intensity;
    float radius;
    float innerConeAngle;
    float outerConeAngle;
    uint shadowMetaIndex;
    float iesProfileIndex;
    float iesIntensityScale;
    float pad0;
};

struct PunctualShadowData
{
    uint firstView;
    uint viewCount;
    uint flags;
    uint ownerKey;
    float atlasWeight;
    float sourceRadius;
    float maxShadowDistance;
    float importance;
};


struct LightResult
{
    vec3 directDiffuse;
    vec3 directSpecular;
    vec3 ambientDiffuse;
    vec3 ambientSpecular;
};

#define MAX_DIRECTION_LIGHTS LIGHT_MAX_DIRECTION_COUNT
#define MAX_POINT_LIGHTS LIGHT_MAX_POINT_COUNT
#define MAX_SPOT_LIGHTS LIGHT_MAX_SPOT_COUNT
#define MAX_RECT_LIGHTS LIGHT_MAX_RECT_COUNT
#define MAX_PUNCTUAL_SHADOWS LIGHT_MAX_PUNCTUAL_SHADOW_METADATA_COUNT
#define MAX_PUNCTUAL_SHADOW_VIEWS LIGHT_MAX_PUNCTUAL_SHADOW_VIEW_COUNT

#define INVALID_SHADOW_INDEX 0xffffffffu
#define PUNCTUAL_SHADOW_HAS_ATLAS          (1u << 0u)
#define PUNCTUAL_SHADOW_FALLBACK_ELIGIBLE  (1u << 1u)
#define PUNCTUAL_SHADOW_HERO               (1u << 2u)
#define PUNCTUAL_SHADOW_AFFECTS_FOG        (1u << 3u)
#define PUNCTUAL_SHADOW_AFFECTS_GI         (1u << 4u)
layout(set = 0, binding = LIGHT_PUNCTUAL_SHADOW_RAW_BINDING)
    uniform sampler2D punctualShadowRaw[PUNCTUAL_SHADOW_ATLAS_COUNT];

#if !defined(LightCBBind)
    #define LightCBBind 0
#endif
#if !defined(LightBinding)
    #define LightBinding 1
#endif
layout(set=LightCBBind, binding=LightBinding, std430) readonly buffer LightsData
{
    uint uPointLightCount;
    uint uSpotLightCount;
    uint uShadowAtlasSize;
    uint uPunctualShadowViewCount;
    vec4 softShadowParams;
    DirectionLightData uDirectionLight;
    PointLightData uPointLights[MAX_POINT_LIGHTS];
    SpotLightData uSpotLights[MAX_SPOT_LIGHTS];
    RectLightData uRectLights[MAX_RECT_LIGHTS];
    PunctualShadowData uPunctualShadows[MAX_PUNCTUAL_SHADOWS];
    PunctualShadowViewData uPunctualShadowViews[MAX_PUNCTUAL_SHADOW_VIEWS];
#ifdef VANS_GI_WORLD_LIGHT_INDEX
    vec4 uGIWorldLightOriginEnabled;
    vec4 uGIWorldLightScale;
    uint uGIWorldLightMasks[3 * 64 * 24];
#endif
};

PunctualShadowViewData GetRectShadowView(uint viewIndex)
{
    return uPunctualShadowViews[viewIndex];
}

#ifdef SCREEN_SPACE_PUNCTUAL_SHADOW
layout(set = 1, binding = 17) uniform sampler2D screenSpaceShadowHZB;

layout(std140, set = 1, binding = 18) uniform ScreenSpaceShadowParamsUBO
{
    vec4 screenSize;
    vec4 punctualRayParams;
    vec4 directionalRayParams;
    vec4 fadeParams;
} uSSS;

float ScreenSpaceContactEdgeFade(vec2 uv)
{
    vec2 pixel = uv * uSSS.screenSize.xy;
    vec2 edge = min(pixel, uSSS.screenSize.xy - pixel);
    return clamp(min(edge.x, edge.y) / max(uSSS.fadeParams.x, 1.0), 0.0, 1.0);
}

float TraceScreenSpaceContactShadow(
    vec3 positionWS,
    vec3 normalWS,
    vec3 lightDirectionWS,
    float maxTraceDistance, bool contactDetail)
{
    float ndotl = dot(normalize(normalWS), normalize(lightDirectionWS));
    float normalFade = smoothstep(-0.05, 0.20, ndotl);
    if (normalFade <= 0.0 || maxTraceDistance <= 0.02)
        return 1.0;

    float traceDistance = min(maxTraceDistance, uSSS.punctualRayParams.x);
    float thickness = uSSS.punctualRayParams.y;
    float normalBias = uSSS.punctualRayParams.z;
    int maxSteps = max(int(uSSS.punctualRayParams.w), 1);
    if (contactDetail)
    {
        traceDistance = min(traceDistance, 0.5);
        thickness = min(thickness, 0.025);
        normalBias = min(normalBias, 0.005);
        maxSteps = min(maxSteps, 12);
    }

    vec3 rayOrigin = positionWS + normalWS * normalBias;
    vec3 rayEnd = rayOrigin + normalize(lightDirectionWS) * traceDistance;

    vec3 startSS;
    vec3 endSS;
    if (!HiZ_ProjectToScreenChecked(ViewMatrix, ProjectionMatrix, rayOrigin, startSS))
        return 1.0;
    if (any(lessThan(startSS.xy, vec2(0.0))) || any(greaterThan(startSS.xy, vec2(1.0))))
        return 1.0;
    bool hasEndProjection = HiZ_ProjectToScreenChecked(ViewMatrix, ProjectionMatrix, rayEnd, endSS);
    if (!hasEndProjection)
        return 1.0;

    vec2 rayUV = endSS.xy - startSS.xy;
    float pixelSpan = length(rayUV * uSSS.screenSize.xy);
    // A sub-pixel ray cannot produce a stable contact shadow. Reject it before
    // entering the hierarchy instead of spending the full iteration budget.
    if (pixelSpan < 1.5)
        return 1.0;

    float minTravel = max(normalBias * 1.5, 0.03);
    float localThickness = thickness * (1.0 + startSS.z * 0.01);
    HiZTraceResult trace = TraceHiZ_UV_Bounded(
        screenSpaceShadowHZB,
        ViewMatrix,
        ProjectionMatrix,
        rayOrigin,
        normalize(lightDirectionWS),
        traceDistance,
        1.0,
        localThickness,
        maxSteps,
        0.05);

    float shadow = 1.0;
    if (trace.hit)
    {
        float rayUvLengthSq = max(dot(rayUV, rayUV), 1e-8);
        float hitT = clamp(dot(trace.uv - startSS.xy, rayUV) / rayUvLengthSq, 0.0, 1.0);
        float travel = hitT * traceDistance;
        float receiverSeparation = abs(trace.depth - startSS.z);
        if (travel >= minTravel && receiverSeparation > normalBias * 0.3)
        {
            float distanceFade = 1.0 - smoothstep(0.65, 1.0, hitT);
            shadow = 1.0 - 0.92 * distanceFade;
        }
    }

    float fade = ScreenSpaceContactEdgeFade(startSS.xy) * normalFade;
    return mix(1.0, shadow, fade * clamp(uSSS.fadeParams.w, 0.0, 1.0));
}

float SamplePunctualScreenSpaceShadow(
    vec3 positionWS,
    vec3 normalWS,
    vec3 lightDirectionWS,
    float distanceToLight)
{
    return TraceScreenSpaceContactShadow(
        positionWS,
        normalWS,
        lightDirectionWS,
        distanceToLight, false);
}
float SampleRectScreenSpaceContactShadow(vec3 positionWS, vec3 normalWS,
    vec3 lightDirectionWS, float distanceToLight)
{
    return TraceScreenSpaceContactShadow(positionWS, normalWS, lightDirectionWS, distanceToLight, true);
}
#else
float SamplePunctualScreenSpaceShadow(
    vec3 positionWS,
    vec3 normalWS,
    vec3 lightDirectionWS,
    float distanceToLight)
{
    return 1.0;
}
float SampleRectScreenSpaceContactShadow(vec3 positionWS, vec3 normalWS,
    vec3 lightDirectionWS, float distanceToLight)
{
    return 1.0;
}
#endif

PointLightData GetPointLight(int index)
{
    return uPointLights[index];
}

SpotLightData GetSpotLight(int index)
{
    return uSpotLights[index];
}

// RectLight 计数从 softShadowParams.z 读取（CPU 端在 UpdateLightCPUData 中写入）。
// 之所以不复用 m_LightCounts[3]：该槽位为 punctual shadow atlas tilesPerRow，shader 已大量依赖。
uint GetRectLightCount()
{
    return uint(softShadowParams.z);
}

RectLightData GetRectLight(int index)
{
    return uRectLights[index];
}

// Range窗口按接收点到灯中心的距离定义；该球完整覆盖单双面有效支持域。
// 原前移半range球会漏掉发光面侧向、仍在range内的接收点。
vec3 GetRectSphereCenter(RectLightData rl)
{
    return rl.position_halfW.xyz;
}

float GetRectSphereRadius(RectLightData rl)
{
    return max(rl.right_range.w, 0.0);
}

#include "PunctualShadowFace.glsl"

uint GetPunctualShadowMetaIndex(uint lightType, int lightIndex)
{
    if (lightIndex < 0)
        return INVALID_SHADOW_INDEX;
    if (lightType == 0u)
        return uint(lightIndex) < uPointLightCount ? uPointLights[lightIndex].shadowMetaIndex : INVALID_SHADOW_INDEX;
    if (lightType == 1u)
        return uint(lightIndex) < uSpotLightCount ? uSpotLights[lightIndex].shadowMetaIndex : INVALID_SHADOW_INDEX;
    return uint(lightIndex) < GetRectLightCount() ? uRectLights[lightIndex].shadowMetaIndex : INVALID_SHADOW_INDEX;
}

bool IsPunctualShadowOwner(PunctualShadowData shadow, uint lightType, int lightIndex)
{
    if (lightIndex < 0 || uint(lightIndex) > PUNCTUAL_SHADOW_OWNER_INDEX_MASK)
        return false;
    uint expected = PUNCTUAL_SHADOW_OWNER_SIGNATURE |
        ((lightType & 0x3u) << PUNCTUAL_SHADOW_OWNER_TYPE_SHIFT) |
        (uint(lightIndex) & PUNCTUAL_SHADOW_OWNER_INDEX_MASK);
    return (shadow.ownerKey & ~PUNCTUAL_SHADOW_OWNER_ATLAS_MASK) == expected;
}

uint GetPunctualShadowAtlasIndex(PunctualShadowData shadow)
{
    return (shadow.ownerKey & PUNCTUAL_SHADOW_OWNER_ATLAS_MASK) >>
        PUNCTUAL_SHADOW_OWNER_ATLAS_SHIFT;
}

bool HasPunctualShadowFlag(uint flags, uint flag)
{
    return (flags & flag) != 0u;
}

int GetPunctualShadowQuality(uint metaIndex)
{
    if (metaIndex == INVALID_SHADOW_INDEX || metaIndex >= uint(MAX_PUNCTUAL_SHADOWS))
        return 0;
    PunctualShadowData shadow = uPunctualShadows[metaIndex];
    if (!HasPunctualShadowFlag(shadow.flags, PUNCTUAL_SHADOW_HAS_ATLAS) ||
        shadow.firstView == INVALID_SHADOW_INDEX || shadow.firstView >= uPunctualShadowViewCount)
        return 0;
    if (HasPunctualShadowFlag(shadow.flags, PUNCTUAL_SHADOW_HERO))
        return 3;
    return uPunctualShadowViews[shadow.firstView].texelBiasParams.w <= 128.0 ? 1 : 2;
}

// The caller validates ownership and selects overlapping cube faces once.
float SampleRectShadowView(uint firstView, uint face, vec3 positionWS, vec3 safeNormal,
    vec3 safeLightDirection, float normalSlope, uint atlasIndex,
    sampler2DShadow shadowMap[PUNCTUAL_SHADOW_ATLAS_COUNT], int quality)
{
    uint viewIndex = firstView + face;
    PunctualShadowViewData view = uPunctualShadowViews[viewIndex];
    float worldTexel = PunctualShadowWorldTexel(view.worldToShadow, positionWS, view.texelBiasParams.x);
    vec3 biasedPosition = positionWS + safeNormal * worldTexel * max(view.texelBiasParams.z, 0.5) * (1.0 + normalSlope * 2.0);
    vec4 clip = view.worldToShadow * vec4(biasedPosition, 1.0);
    if (clip.w <= 1e-6) return 1.0;
    PunctualShadowReceiver receiver = BuildPunctualShadowReceiver(view.worldToShadow,
        positionWS, biasedPosition, safeNormal, safeLightDirection, view.texelBiasParams);
    if (receiver.depth <= 0.0 || receiver.depth >= 1.0) return 1.0;
    vec2 atlasUV = clamp(receiver.uv * view.atlasScaleBias.xy + view.atlasScaleBias.zw,
        view.atlasClamp.xy, view.atlasClamp.zw);
    float inverseAtlasSize = 1.0 / max(float(uShadowAtlasSize), 1.0);
    vec2 receiverAtlasUV = receiver.uv * view.atlasScaleBias.xy + view.atlasScaleBias.zw;
    vec2 projectedCenter = (receiver.uv - 0.5) * view.atlasScaleBias.xy;
    vec4 sourceAxes = view.rectSourceAxes - vec4(projectedCenter * view.rectSourceDepth.x,
        projectedCenter * view.rectSourceDepth.y);
    receiver.depth += dot(receiver.depthGradient, (atlasUV - receiverAtlasUV) / inverseAtlasSize);
    return SampleRectShadowPCSS(receiver, atlasUV, view.atlasClamp, sourceAxes,
        view.depthToInverseZ, 1.0 / clip.w, inverseAtlasSize, worldTexel,
        punctualShadowRaw, shadowMap, atlasIndex,
        quality, firstView, viewIndex, view.rectSourceDepth);
}

// Unified cached-atlas sampler. qualityProfile: 0=hard, 1=4 tap,
// 2=8 tap, 3=12 tap. Hardware comparison filtering supplies bilinear PCF
// for every tap, so this replaces the legacy four-fetch manual comparison.
float SamplePunctualShadowAtlas(
    vec3 positionWS,
    vec3 normalWS,
    vec3 lightDirectionWS,
    sampler2DShadow shadowMap[PUNCTUAL_SHADOW_ATLAS_COUNT],
    uint lightType,
    int lightIndex,
    int qualityProfile)
{
    uint metaIndex = GetPunctualShadowMetaIndex(lightType, lightIndex);
    if (metaIndex == INVALID_SHADOW_INDEX || metaIndex >= uint(MAX_PUNCTUAL_SHADOWS))
        return 1.0;

    PunctualShadowData shadow = uPunctualShadows[metaIndex];
    if (!HasPunctualShadowFlag(shadow.flags, PUNCTUAL_SHADOW_HAS_ATLAS) ||
        shadow.firstView == INVALID_SHADOW_INDEX || shadow.viewCount == 0u ||
        !IsPunctualShadowOwner(shadow, lightType, lightIndex))
        return 1.0;

    uint atlasIndex = GetPunctualShadowAtlasIndex(shadow);
    if (atlasIndex >= PUNCTUAL_SHADOW_ATLAS_COUNT)
        return 1.0;
#ifdef PUNCTUAL_SHADOW_CONSUMER_FOG
    if (!HasPunctualShadowFlag(shadow.flags, PUNCTUAL_SHADOW_AFFECTS_FOG))
        return 1.0;
#endif
#ifdef PUNCTUAL_SHADOW_CONSUMER_GI
    if (!HasPunctualShadowFlag(shadow.flags, PUNCTUAL_SHADOW_AFFECTS_GI))
        return 1.0;
#endif

    if (shadow.firstView >= uPunctualShadowViewCount ||
        shadow.viewCount > uPunctualShadowViewCount - shadow.firstView)
        return 1.0;

    vec3 safeNormal = normalWS * inversesqrt(max(dot(normalWS, normalWS), 1e-8));
    vec3 safeLightDirection = lightDirectionWS * inversesqrt(max(dot(lightDirectionWS, lightDirectionWS), 1e-8));
    safeNormal *= dot(safeNormal, safeLightDirection) < 0.0 ? -1.0 : 1.0;
    float normalSlope = 1.0 - clamp(dot(safeNormal, safeLightDirection), 0.0, 1.0);
    if (lightType == 2u)
    {
        if (shadow.viewCount != 6u) return 1.0;
        vec3 direction = positionWS - uRectLights[lightIndex].position_halfW.xyz;
        vec3 weights = RectShadowFaceWeights(direction);
        int rectQuality = qualityProfile;
#if defined(PUNCTUAL_SHADOW_CONSUMER_FOG) || defined(PUNCTUAL_SHADOW_CONSUMER_GI)
        rectQuality = 1;
#endif
        float visibility = 0.0;
        for (int axis = 0; axis < 3; ++axis)
        {
            if (weights[axis] <= 0.0) continue;
            uint face = uint(axis * 2) + (direction[axis] < 0.0 ? 1u : 0u);
            visibility += weights[axis] * SampleRectShadowView(shadow.firstView, face,
                positionWS, safeNormal, safeLightDirection, normalSlope, atlasIndex, shadowMap, rectQuality);
        }
        return mix(1.0, visibility, clamp(shadow.atlasWeight, 0.0, 1.0));
    }
    vec3 shadowOrigin = lightType == 0u ? uPointLights[lightIndex].position.xyz : vec3(0.0);
    uint face = lightType == 0u ? uint(GetCubemapFaceIndex(positionWS - shadowOrigin)) : 0u;
    if (face >= shadow.viewCount) return 1.0;
    PunctualShadowViewData shadowView = uPunctualShadowViews[shadow.firstView + face];
    float worldTexel = PunctualShadowWorldTexel(shadowView.worldToShadow,
        positionWS, shadowView.texelBiasParams.x);
    float normalBias = shadowView.texelBiasParams.z;
    vec3 biasedPosition = positionWS + safeNormal *
        worldTexel * normalBias * (1.0 + normalSlope * 2.0);

    // 法线偏移可能越过立方体面边界，最终投影必须重新选面。
    if (lightType == 0u)
        face = uint(GetCubemapFaceIndex(biasedPosition - shadowOrigin));
    if (face >= shadow.viewCount)
        return 1.0;
    shadowView = uPunctualShadowViews[shadow.firstView + face];

    vec4 clip = shadowView.worldToShadow * vec4(biasedPosition, 1.0);
    if (clip.w <= 1e-6)
        return 1.0;
    PunctualShadowReceiver receiver = BuildPunctualShadowReceiver(shadowView.worldToShadow,
        positionWS, biasedPosition, safeNormal, safeLightDirection, shadowView.texelBiasParams);
    vec2 localUV = receiver.uv;
    float receiverDepth = receiver.depth;
    if (receiverDepth <= 0.0 || receiverDepth >= 1.0)
        return 1.0;

    // The projection contains a gutter guard band. Clamp tiny face/cone-edge
    // excursions into that guard band instead of returning fully lit, which
    // otherwise creates bright seams and visible light leaks.
    localUV = clamp(localUV, vec2(0.0), vec2(1.0));

    vec2 atlasUV = localUV * shadowView.atlasScaleBias.xy + shadowView.atlasScaleBias.zw;
    atlasUV = clamp(atlasUV, shadowView.atlasClamp.xy, shadowView.atlasClamp.zw);

    int tapCount = qualityProfile <= 0 ? 1 : (qualityProfile == 1 ? 4 : (qualityProfile == 2 ? 8 : 12));
    float lightRange = max(lightType == 0u ? uPointLights[lightIndex].radius :
        uSpotLights[lightIndex].radius, 0.001);
    float distanceToLight = length((lightType == 0u ? shadowOrigin :
        uSpotLights[lightIndex].position.xyz) - positionWS);

    float penumbraTexels = clamp(
        0.75 + shadow.sourceRadius * (distanceToLight / lightRange) * 12.0,
        0.75,
        qualityProfile >= 3 ? 5.0 : 3.5);
    vec2 atlasTexel = vec2(1.0 / max(float(uShadowAtlasSize), 1.0));
    float stableAngle = RandomInterLeaved(floor(atlasUV * float(uShadowAtlasSize) / 8.0)) * TWO_PI;
    vec2 rotation = vec2(cos(stableAngle), sin(stableAngle));

    float visibility = 0.0;
    for (int tap = 0; tap < 12; ++tap)
    {
        if (tap >= tapCount)
            break;
        vec2 kernel = tapCount == 1 ? vec2(0.0) : fibonacciSpiralDirection[tap];
        kernel = vec2(kernel.x * rotation.x - kernel.y * rotation.y,
                      kernel.x * rotation.y + kernel.y * rotation.x);
        vec2 sampleUV = clamp(
            atlasUV + kernel * penumbraTexels * atlasTexel,
            shadowView.atlasClamp.xy,
            shadowView.atlasClamp.zw);
        float depthReference = PunctualShadowComparisonDepth(receiver,
            (sampleUV - (receiver.uv * shadowView.atlasScaleBias.xy + shadowView.atlasScaleBias.zw)) * float(uShadowAtlasSize),
            fract(sampleUV * float(uShadowAtlasSize) - 0.5));
        visibility += textureLod(shadowMap[nonuniformEXT(atlasIndex)], vec3(sampleUV, depthReference), 0.0);
    }
    visibility /= float(tapCount);
    return mix(1.0, visibility, clamp(shadow.atlasWeight, 0.0, 1.0));
}




// Surface receivers share the perspective texel scale and per-tap receiver-plane correction.
float SamplePointShadowMapBRDF(vec3 position_world, vec3 normalWS, vec3 lightDirectionWS, sampler2DShadow shadowMap[PUNCTUAL_SHADOW_ATLAS_COUNT], int lightIndex)
{
    uint metaIndex = uPointLights[lightIndex].shadowMetaIndex;
    int quality = GetPunctualShadowQuality(metaIndex);
    return SamplePunctualShadowAtlas(position_world, normalWS, lightDirectionWS, shadowMap, 0u, lightIndex, quality);
}

float SampleSpotShadowMapBRDF(vec3 position_world, vec3 normalWS, vec3 lightDirectionWS, sampler2DShadow shadowMap[PUNCTUAL_SHADOW_ATLAS_COUNT], int lightIndex)
{
    uint metaIndex = uSpotLights[lightIndex].shadowMetaIndex;
    int quality = GetPunctualShadowQuality(metaIndex);
    return SamplePunctualShadowAtlas(position_world, normalWS, lightDirectionWS, shadowMap, 1u, lightIndex, quality);
}

// RectLight uses the same metadata/view indirection as point and spot lights.
float SampleRectShadowMapBRDF(vec3 position_world, vec3 normalWS, vec3 lightDirectionWS, sampler2DShadow shadowMap[PUNCTUAL_SHADOW_ATLAS_COUNT], int lightIndex)
{
    uint metaIndex = uRectLights[lightIndex].shadowMetaIndex;
    int quality = GetPunctualShadowQuality(metaIndex);
    return SamplePunctualShadowAtlas(position_world, normalWS, lightDirectionWS, shadowMap, 2u, lightIndex, quality);
}

// SamplePunctualShadowAtlas already resolves Atlas against unshadowed visibility:
//   atlasResolved = mix(1, atlasVisibility, atlasWeight).
// Replacing the unshadowed endpoint with a selected screen-space fallback can
// therefore be done exactly without sampling the Atlas a second time.
float BlendPunctualShadowFallback(
    float atlasResolved,
    float fallbackVisibility,
    uint lightType,
    int lightIndex)
{
    // Selected Rect lights also supply short contact detail for thin casters
    // deliberately excluded from the Atlas; it supplements a resident shadow.
    if (lightType == 2u)
        return min(atlasResolved, fallbackVisibility);
    uint metaIndex = GetPunctualShadowMetaIndex(lightType, lightIndex);
    float atlasWeight = 0.0;
    if (metaIndex != INVALID_SHADOW_INDEX && metaIndex < uint(MAX_PUNCTUAL_SHADOWS))
    {
        PunctualShadowData shadow = uPunctualShadows[metaIndex];
        if (HasPunctualShadowFlag(shadow.flags, PUNCTUAL_SHADOW_HAS_ATLAS) &&
            IsPunctualShadowOwner(shadow, lightType, lightIndex))
            atlasWeight = clamp(shadow.atlasWeight, 0.0, 1.0);
    }
    return clamp(atlasResolved + (fallbackVisibility - 1.0) * (1.0 - atlasWeight), 0.0, 1.0);
}

// ============================================================================
// Cascade Shadow Map sampling
// ============================================================================

// Select the best cascade for a given view-space depth.
int SelectCascade(float viewDepth)
{
    for (int i = 0; i < CASCADE_COUNT; ++i)
    {
        if (viewDepth < uDirectionLight.cascadeSplits[i])
            return i;
    }
    return CASCADE_COUNT - 1;
}

// Directional-light PCSS on a single cascade layer.  Raw blocker depths are
// always fetched with texelFetch; the final filter performs compare-before-
// bilinear interpolation, avoiding the invalid "linear depth then compare"
// behaviour that produced contour bands at shadow discontinuities.
#include "CascadeShadowReceiver.glsl"

CascadeProjection ProjectCascade(vec3 positionWS, int cascadeIdx)
{
    return ProjectCascadeMatrix(uDirectionLight.shadowMatrix[cascadeIdx], positionWS);
}

CascadeReceiver BuildCascadeReceiver(vec3 positionWS, vec3 geometricNormalWS, int cascadeIdx, ivec2 size)
{
    return BuildCascadeReceiverMatrix(uDirectionLight.shadowMatrix[cascadeIdx], positionWS,
        geometricNormalWS, size, uDirectionLight.cascadeTexelSize[cascadeIdx],
        uDirectionLight.cascadeDepthScale[cascadeIdx], uDirectionLight.cascadeNormalBias[cascadeIdx]);
}

// 为无法在每个积分步执行 PCSS 的效果提供稳定、固定成本的级联阴影查询。
// 级联矩阵与选择逻辑仍由 LightsData 统一持有；调用方只选择单点或四点比较过滤。
#ifdef VANS_WORLD_SHADOW_RECEIVER
float SampleCascadeShadowFast(
    sampler2DArrayShadow cascadeShadowMap,
    vec3 positionWS,
    vec3 normalWS,
    float viewDepth,
    float depthBias,
    float normalBias,
    int quality)
{
    if (uDirectionLight.intensity <= 0.0)
        return 1.0;

    float lastSplit = uDirectionLight.cascadeSplits[CASCADE_COUNT - 1];
    if (viewDepth >= lastSplit)
        return SampleWorldShadow(positionWS, normalWS);
    int cascadeIdx = SelectCascade(max(viewDepth, 0.0));
    CascadeProjection p = ProjectCascade(
        positionWS + normalize(normalWS) * max(normalBias, 0.0), cascadeIdx);
    if (p.valid <= 0.0)
        return BlendCascadeWithWorldShadow(1.0, positionWS, normalWS, viewDepth, lastSplit);

    float receiverDepth = p.depth - max(depthBias, 0.0);
    float visibility = 0.0;
    if (quality <= 0)
        visibility = texture(cascadeShadowMap, vec4(p.uv, float(cascadeIdx), receiverDepth));
    else
    {
        vec2 texel = 1.0 / vec2(textureSize(cascadeShadowMap, 0).xy);
        const vec2 offsets[4] = vec2[](
            vec2(-0.5, -0.5), vec2(0.5, -0.5),
            vec2(-0.5, 0.5), vec2(0.5, 0.5));
        for (int tap = 0; tap < 4; ++tap)
        {
            visibility += texture(cascadeShadowMap,
                vec4(p.uv + offsets[tap] * texel,
                     float(cascadeIdx), receiverDepth));
        }
        visibility *= 0.25;
    }

    return BlendCascadeWithWorldShadow(visibility, positionWS, normalWS, viewDepth, lastSplit);
}
#endif

float FetchCascadeDepthR32(sampler2DArray shadowMap, ivec2 texel, int cascadeIdx)
{
    ivec3 size = textureSize(shadowMap, 0);
    texel = clamp(texel, ivec2(0), size.xy - ivec2(1));
    return texelFetch(shadowMap, ivec3(texel, cascadeIdx), 0).r;
}

vec2 CascadeDiskSample(int sampleIndex, int sampleCount, bool clumped)
{
    float u = (float(sampleIndex) + 0.5) / float(sampleCount);
    float radius = clumped ? u : sqrt(u);
    return fibonacciSpiralDirection[sampleIndex] * radius;
}

// Fixed PCSS kernels. Keeping the radius distribution in shader constants
// removes the per-pixel divide/sqrt work from every blocker and filter tap.
const vec2 CASCADE_BLOCKER_KERNEL[16] = vec2[](
    vec2(0.031250000, 0.000000000), vec2(-0.069128332, 0.063327215),
    vec2(0.013660269, -0.155651725), vec2(0.133096001, 0.173600164),
    vec2(-0.276950668, -0.048988674), vec2(0.290040883, -0.184500268),
    vec2(-0.105464249, 0.392321749), vec2(-0.216050168, -0.415991451),
    vec2(0.499014439, 0.182239273), vec2(-0.548830174, 0.226549118),
    vec2(0.278148934, -0.594388116), vec2(0.215110278, 0.685805461),
    vec2(-0.675946258, -0.391724673), vec2(0.824070184, -0.181169518),
    vec2(-0.521211045, 0.741369077), vec2(-0.124494731, -0.960717245));

const vec2 CASCADE_FILTER_KERNEL[24] = vec2[](
    vec2(0.144337567, 0.000000000), vec2(-0.184342220, 0.168872574),
    vec2(0.028216531, -0.321512821), vec2(0.232351428, 0.303061293),
    vec2(-0.426393447, -0.075422997), vec2(0.403917096, -0.256938994),
    vec2(-0.135102364, 0.502574059), vec2(-0.257654860, -0.496098754),
    vec2(0.559007984, 0.204148819), vec2(-0.581554659, 0.240057309),
    vec2(0.280347774, -0.599086910), vec2(0.207169874, 0.660490204),
    vec2(-0.624412406, -0.361859752), vec2(0.732506830, -0.161039572),
    vec2(-0.447037516, 0.635864865), vec2(-0.103276018, -0.796973900),
    vec2(0.634013454, 0.534347210), vec2(-0.853183369, 0.035281811),
    vec2(0.622331773, -0.619303235), vec2(-0.041636407, 0.900425682),
    vec2(-0.592150680, -0.709594418), vec2(0.938032060, 0.126210887),
    vec2(-0.794792667, 0.552996036), vec2(0.217183072, -0.965400528));

const vec2 CASCADE_ROTATION_CS[CASCADE_COUNT] = vec2[](
    vec2(1.000000000, 0.000000000),
    vec2(-0.047220096, 0.998884509),
    vec2(-0.995540525, -0.094334845));

vec2 RotateCascadeDiskSample(vec2 sampleOffset, int cascadeIdx)
{
    // One stable rotation per cascade.  A circular low-discrepancy kernel does
    // not need per-pixel/frame noise, which would trade contouring for shimmer.
	vec2 cs = CASCADE_ROTATION_CS[clamp(cascadeIdx, 0, CASCADE_COUNT - 1)];
	float c = cs.x;
	float s = cs.y;
    return vec2(c * sampleOffset.x - s * sampleOffset.y,
                s * sampleOffset.x + c * sampleOffset.y);
}

float CascadeSunAngularRadius()
{
    // Physical solar angular radius is about 0.266 degrees.  Preserve the
    // existing 0.3 softness setting as the neutral artistic scale.
    const float solarAngularRadius = 0.00464258;
    float artisticScale = clamp(softShadowParams.y / 0.3, 0.0, 4.0);
    return solarAngularRadius * artisticScale;
}

float CascadeFootprintConfidence(vec2 uv, ivec2 size, float radiusTexels)
{
    vec2 edgeTexels = min(uv, vec2(1.0) - uv) * vec2(size);
    float nearestEdge = min(edgeTexels.x, edgeTexels.y);
    return smoothstep(max(radiusTexels * 0.5, 1.0), radiusTexels + 1.5, nearestEdge);
}

float FindCascadeAverageBlockerSeparation(
    sampler2DArray shadowMap, CascadeReceiver receiver, int cascadeIdx,
    float searchRadiusTexels, ivec2 size)
{
    vec2 center = receiver.projection.uv * vec2(size);
    float separationSum = 0.0;
    float blockerCount = 0.0;
    for (int i = 0; i < 16; ++i)
    {
        vec2 disk = RotateCascadeDiskSample(CASCADE_BLOCKER_KERNEL[i], cascadeIdx);
        ivec2 texel = clamp(ivec2(floor(center + disk * searchRadiusTexels)), ivec2(0), size - 1);
        float depth = FetchCascadeDepthR32(shadowMap, texel, cascadeIdx);
        float reference = CascadeReceiverDepth(receiver, vec2(texel) + 0.5 - center);
        if (depth < reference)
        {
            // 物理间距使用原接收平面，不能混入法线偏移和数值 bias。
            separationSum += max(reference + receiver.depthBias + receiver.planeClearance - depth, 0.0);
            blockerCount += 1.0;
        }
    }
    return blockerCount > 0.0 ? separationSum / blockerCount : 0.0;
}

float FilterCascadePCF(sampler2DArray shadowMap, CascadeReceiver receiver,
    int cascadeIdx, float filterRadiusTexels, ivec2 size)
{
    if (filterRadiusTexels <= 1.0)
        return FilterCascadeReceiverTent(shadowMap, cascadeIdx, receiver, size);
    float visibility = 0.0;
    for (int i = 0; i < 24; ++i)
    {
        vec2 disk = RotateCascadeDiskSample(CASCADE_FILTER_KERNEL[i], cascadeIdx);
        vec2 uv = receiver.projection.uv + disk * filterRadiusTexels / vec2(size);
#ifdef VANS_CASCADE_COMPARE
        visibility += texture(VANS_CASCADE_COMPARE, vec4(uv, float(cascadeIdx), CascadeComparisonDepth(receiver, uv, size)));
#else
        visibility += CompareCascadeReceiverBilinear(shadowMap, uv, cascadeIdx, receiver, size);
#endif
    }
    float filtered = visibility / 24.0;
    if (filterRadiusTexels < 1.25)
        filtered = mix(FilterCascadeReceiverTent(shadowMap, cascadeIdx, receiver, size), filtered,
            smoothstep(1.0, 1.25, filterRadiusTexels));
    return filtered;
}

#ifdef VANS_CASCADE_COMPARE
vec2 QueryCascadeMinMax(vec2 uv, int cascadeIdx, float radiusTexels, ivec2 shadowSize);
#endif

float SampleCascadeShadowMap_PCSS(vec3 positionWS, vec3 normalWS,
    sampler2DArray cascadeShadowMap, int cascadeIdx, out float projectionValid)
{
    ivec2 size = textureSize(cascadeShadowMap, 0).xy;
    CascadeReceiver receiver = BuildCascadeReceiver(positionWS, normalWS, cascadeIdx, size);
    CascadeProjection p = receiver.projection;
    projectionValid = p.valid;
    if (projectionValid <= 0.0) return 1.0;
    float maxRadius = max(uDirectionLight.cascadeFilterRadius[cascadeIdx], 2.0);
    float depthRange = 1.0 / max(uDirectionLight.cascadeDepthScale[cascadeIdx], 1e-6);
    float texelWorld = max(uDirectionLight.cascadeTexelSize[cascadeIdx], 1e-6);
    float angularRadius = tan(CascadeSunAngularRadius());
    float searchRadius = clamp(max(p.depth, 0.0) * depthRange * angularRadius / texelWorld, 2.0, maxRadius);
    projectionValid *= CascadeFootprintConfidence(p.uv, size, searchRadius);
    if (projectionValid <= 0.0) return 1.0;
#ifdef VANS_CASCADE_COMPARE
    // 覆盖所有可能的 PCSS 采样，并将接收平面的深度变化纳入保守分类。
    float queryRadius = maxRadius + 1.0;
    vec2 classifiedRange = QueryCascadeMinMax(p.uv, cascadeIdx, queryRadius, size);
    float centerDepth = CascadeReceiverDepth(receiver, vec2(0.0));
    float depthVariation = dot(abs(receiver.depthGradient), vec2(queryRadius));
    if (centerDepth + depthVariation <= classifiedRange.x) return 1.0;
    if (centerDepth - depthVariation > classifiedRange.y) return 0.0;
#endif
    float separation = FindCascadeAverageBlockerSeparation(cascadeShadowMap, receiver,
        cascadeIdx, searchRadius, size);
    // 稀疏搜索未命中不等于没有遮挡；小核保留中心附近的细薄投影。
    float radius = clamp(separation * depthRange * angularRadius / texelWorld, 0.75, maxRadius);
    projectionValid *= CascadeFootprintConfidence(p.uv, size, radius);
    return FilterCascadePCF(cascadeShadowMap, receiver, cascadeIdx, radius, size);
}

float ComputeCascadeBlendFactor(float viewDepth, int cascadeIdx)
{
    if (cascadeIdx >= CASCADE_COUNT - 1)
        return 0.0;

    float splitDist = uDirectionLight.cascadeSplits[cascadeIdx];
    float nextSplit = uDirectionLight.cascadeSplits[cascadeIdx + 1];
    float prevSplit = (cascadeIdx > 0) ? uDirectionLight.cascadeSplits[cascadeIdx - 1] : 0.0;
    float cascadeSpan = max(nextSplit - prevSplit, 1.0);
    float band = clamp(cascadeSpan * 0.08, 1.0, 25.0);
    return smoothstep(splitDist - band, splitDist + band, viewDepth);
}

float ResolveCascadeShadowPCSS(vec3 positionWS, vec3 normalWS, sampler2DArray cascadeShadowMap, float viewDepth)
{
    int current = SelectCascade(viewDepth);
    float nearMix = current == 0 ? 0.0 : 1.0 - ComputeCascadeBlendFactor(viewDepth, current - 1);
    float farMix = ComputeCascadeBlendFactor(viewDepth, current);
    float shadow = 1.0, valid = 0.0;
    float farther = 1.0, farValid = 0.0;
    for (int pass = 0; pass < 3; ++pass)
    {
        // Test the current split, then the coarser and finer neighbours once each.
        int split = current + (pass == 0 ? 0 : (pass == 1 ? 1 : -1));
        if (split < 0 || split >= CASCADE_COUNT) continue;
        if (pass == 1 && valid >= 0.95 && farMix <= 0.0) continue;
        if (pass == 2 && valid > 0.0 && nearMix <= 0.0 &&
            (current < CASCADE_COUNT - 1 || valid >= 0.95)) break;
        float confidence;
        float value = SampleCascadeShadowMap_PCSS(positionWS, normalWS, cascadeShadowMap, split, confidence);
        if (pass == 0)
        {
            shadow = value;
            valid = confidence;
            continue;
        }
        if (confidence <= 0.0) continue;
        if (valid <= 0.0) return value;
        if (valid < 0.95 && confidence > valid && (pass == 1 || current == CASCADE_COUNT - 1))
            shadow = mix(value, shadow, valid);
        if (pass == 1)
        {
            farther = value;
            farValid = confidence;
        }
        else if (nearMix > 0.0) shadow = mix(shadow, value, nearMix);
    }
    if (valid <= 0.0) return 1.0;
    return farMix > 0.0 && farValid > 0.0 ? mix(shadow, farther, farMix) : shadow;
}

#ifdef VANS_WORLD_SHADOW_RECEIVER
float SampleCascadeShadow(vec3 positionWS, vec3 normalWS, sampler2DArray cascadeShadowMap, float viewDepth)
{
    float lastSplit = uDirectionLight.cascadeSplits[CASCADE_COUNT - 1];
    if (viewDepth >= lastSplit)
        return SampleWorldShadow(positionWS, normalWS);
    float visibility = ResolveCascadeShadowPCSS(positionWS, normalWS, cascadeShadowMap, viewDepth);
    return BlendCascadeWithWorldShadow(visibility, positionWS, normalWS, viewDepth, lastSplit);
}
#endif

// Cascade shadow map version of CalculateDirectLight
// Forward declaration: EvaluateRectLightLTC is defined in Lighting/RectLightLTC.glsl,
// which downstream shaders include AFTER this file (RectLightLTC depends on
// RectLightData/GetRectLight declared above).  GLSL needs the prototype here so
// CalculateDirectLight can reference the function before its definition.
void EvaluateRectLightLTC(
    RectLightData rl,
    vec3 N, vec3 V, vec3 P,
    float roughness, vec3 diffuseColor, vec3 F0,
    out vec3 outDiffuse, out vec3 outSpecular);

// Forward declaration: SampleIESProfile is defined in Deferred.frag after the
// iesProfileTexture sampler2DArray binding (set=1, binding=16).
// profileIndex = -1 means "no IES", in which case callers should skip the call.
float SampleIESProfile(int profileIndex, vec3 lightDir, vec3 nadirDir);

void CalculateDirectLight(BRDFData brdfData, float directionalShadow,
                          sampler2DShadow punctualShadowMap[PUNCTUAL_SHADOW_ATLAS_COUNT],
                          inout LightResult lightResult)
{
    lightResult.directDiffuse = vec3(0);
    lightResult.directSpecular = vec3(0);

    vec3 diffuseResult = vec3(0);
    vec3 specularResult = vec3(0);
    DirectBRDF(brdfData, uDirectionLight.direction.rgb, diffuseResult, specularResult);
    vec3 directionalIrradiance =
        uDirectionLight.color.rgb * uDirectionLight.intensity * SampleSurfaceLightCookie(0, brdfData.positionWS);
    diffuseResult *= directionalIrradiance;
    specularResult *= directionalIrradiance;

	float shadowValue = directionalShadow;
    diffuseResult *= shadowValue;
    specularResult *= shadowValue;

    lightResult.directDiffuse += diffuseResult;
    lightResult.directSpecular += specularResult;

#ifdef TILE_LIGHT
    // --- TileLight 分格裁剪路径（仅 Fragment Shader，需搭配 TileLightData.glsl + define TILE_LIGHT）---
    TileLightHeader _tileLightHdr = GetFragTileLightHeader();

    // 点光源（仅遍历当前 tile 内的光源）
    for (TileLightIterator _ptk = GetTilePointLights(_tileLightHdr); AdvanceTileLight(_ptk);)
    {
        uint i = _ptk.lightIndex;
        PointLightData pointLight = GetPointLight(int(i));
        vec3 lightDirection = pointLight.position.xyz - brdfData.positionWS;
        float distance = length(lightDirection);
        if (distance > pointLight.radius) continue;

        lightDirection /= distance;
        // 普通 DirectBRDF 对背面光源严格返回零，先排除后再执行只读采样。
        if (dot(brdfData.normal, lightDirection) <= 0.0) continue;
        pointLight.color.rgb *= SampleSurfaceLightCookie(1 + int(i), brdfData.positionWS);
        float attenuation = 1.0 - (distance / pointLight.radius);
        attenuation *= attenuation;

        float shadowValue = SamplePointShadowMapBRDF(brdfData.positionWS, brdfData.normal, lightDirection, punctualShadowMap, int(i));
        if (IsPointShadowFallbackSelected(_tileLightHdr, i))
        {
            shadowValue = BlendPunctualShadowFallback(
                shadowValue,
                SamplePunctualScreenSpaceShadow(brdfData.positionWS, brdfData.normal, lightDirection, distance),
                0u, int(i));
        }
        attenuation *= shadowValue;

#ifdef IES_PROFILE_ENABLED
        int ptIESIdx = int(pointLight.iesProfileIndex);
        if (ptIESIdx >= 0)
        {
            // 点光源 NADIR 轴使用世界空间向下方向（Type C IES 光源通常竖直安装）
            attenuation *= SampleIESProfile(ptIESIdx, lightDirection, vec3(0.0, -1.0, 0.0));
        }
#endif

        vec3 diffuseResult  = vec3(0);
        vec3 specularResult = vec3(0);
        DirectBRDF(brdfData, lightDirection, diffuseResult, specularResult);
        diffuseResult  *= pointLight.color.rgb * pointLight.intensity * attenuation;
        specularResult *= pointLight.color.rgb * pointLight.intensity * attenuation;

        lightResult.directDiffuse  += diffuseResult;
        lightResult.directSpecular += specularResult;
    }

    // 聚光灯
    for (TileLightIterator _spk = GetTileSpotLights(_tileLightHdr); AdvanceTileLight(_spk);)
    {
        uint i = _spk.lightIndex;
        SpotLightData spotLight = GetSpotLight(int(i));
        vec3 lightDirection = spotLight.position.xyz - brdfData.positionWS;
        float distance = length(lightDirection);
        if (distance > spotLight.radius) continue;

        lightDirection /= distance;
        // 保留皮肤、植被等专用背面散射；此处仅是普通 PBR 的既有零贡献条件。
        if (dot(brdfData.normal, lightDirection) <= 0.0) continue;
        float attenuation = 1.0 - (distance / spotLight.radius);
        attenuation *= attenuation;

        float coneAngle = dot(normalize(spotLight.direction.xyz), normalize(lightDirection));
        if (coneAngle < cos(spotLight.outerConeAngle)) continue;
        spotLight.color.rgb *= SampleSurfaceLightCookie(LIGHT_COOKIE_SPOT_OFFSET + int(i), brdfData.positionWS);

        float innerConeAngle  = cos(spotLight.innerConeAngle);
        float outerConeAngle  = cos(spotLight.outerConeAngle);
        float coneAttenuation = clamp((coneAngle - outerConeAngle) / (innerConeAngle - outerConeAngle), 0.0, 1.0);

        float shadowValue = SampleSpotShadowMapBRDF(brdfData.positionWS, brdfData.normal, lightDirection, punctualShadowMap, int(i));
        if (IsSpotShadowFallbackSelected(_tileLightHdr, i))
        {
            shadowValue = BlendPunctualShadowFallback(
                shadowValue,
                SamplePunctualScreenSpaceShadow(brdfData.positionWS, brdfData.normal, lightDirection, distance),
                1u, int(i));
        }
        attenuation *= shadowValue;

#ifdef IES_PROFILE_ENABLED
        int spIESIdx = int(spotLight.iesProfileIndex);
        if (spIESIdx >= 0)
        {
            // 聚光灯 NADIR 轴 = 聚光灯朝向（direction.xyz 已在 CPU 端归一化）
            attenuation *= SampleIESProfile(spIESIdx, lightDirection, spotLight.direction.xyz)
                         * spotLight.iesIntensityScale;
        }
#endif

        vec3 diffuseResult  = vec3(0);
        vec3 specularResult = vec3(0);
        DirectBRDF(brdfData, lightDirection, diffuseResult, specularResult);
        diffuseResult  *= spotLight.color.rgb * spotLight.intensity * attenuation * coneAttenuation;
        specularResult *= spotLight.color.rgb * spotLight.intensity * attenuation * coneAttenuation;

        lightResult.directDiffuse  += diffuseResult;
        lightResult.directSpecular += specularResult;
    }

    // RectLight (LTC) — TileLight 路径：仅遍历当前 tile 内的面光源
    if (_tileLightHdr.rectCount > 0u)
    {
        vec3 ltcF0_t = mix(brdfData.fresnel0, brdfData.albedo, brdfData.metallic);
        vec3 ltcDiffColor_t = brdfData.albedo * (1.0 - brdfData.metallic);
        for (TileLightIterator _rck = GetTileRectLights(_tileLightHdr); AdvanceTileLight(_rck);)
    {
        uint i = _rck.lightIndex;
            RectLightData rl = GetRectLight(int(i));
            if (!RectLightAffectsPosition(rl, brdfData.positionWS) ||
                !RectLightMayReachReceiverSide(rl, brdfData.positionWS, brdfData.normal)) continue;
        rl.color_twoSided.rgb *= SampleSurfaceLightCookie(LIGHT_COOKIE_RECT_OFFSET + int(i), brdfData.positionWS);
            vec3 rectD = vec3(0.0);
            vec3 rectS = vec3(0.0);
            EvaluateRectLightLTC(
                rl,
                brdfData.normal, brdfData.viewDirection, brdfData.positionWS,
                brdfData.roughness, ltcDiffColor_t, ltcF0_t,
                rectD, rectS);
            uint shadowMetaIndex = rl.shadowMetaIndex;
            if (shadowMetaIndex != INVALID_SHADOW_INDEX)
            {
                vec3 lightDirRect = normalize(rl.position_halfW.xyz - brdfData.positionWS);
                float shadowVal = SampleRectShadowMapBRDF(brdfData.positionWS, brdfData.geometricNormal, lightDirRect, punctualShadowMap, int(i));
                if (IsRectShadowFallbackSelected(_tileLightHdr, i))
                {
                    float rectDistance = length(rl.position_halfW.xyz - brdfData.positionWS);
                    shadowVal = BlendPunctualShadowFallback(
                        shadowVal,
                        SampleRectScreenSpaceContactShadow(brdfData.positionWS, brdfData.normal, lightDirRect, rectDistance),
                        2u, int(i));
                }
                rectD *= shadowVal;
                rectS *= shadowVal;
            }
            lightResult.directDiffuse  += rectD;
            lightResult.directSpecular += rectS;
        }
    }
#else
    // --- 原始 O(N) 全局循环路径（非 TILE_LIGHT 路径）---
    // Point lights
    for (uint i = 0; i < uPointLightCount; ++i)
    {
        PointLightData pointLight = GetPointLight(int(i));
        pointLight.color.rgb *= SampleSurfaceLightCookie(1 + int(i), brdfData.positionWS);
        vec3 lightDirection = pointLight.position.xyz - brdfData.positionWS;
        float distance = length(lightDirection);
        if (distance > pointLight.radius) continue;

        lightDirection /= distance;
        float attenuation = 1.0 - (distance / pointLight.radius);
        attenuation *= attenuation;

        float shadowValue = SamplePointShadowMapBRDF(brdfData.positionWS, brdfData.normal, lightDirection, punctualShadowMap, int(i));
        attenuation *= shadowValue;

#ifdef IES_PROFILE_ENABLED
        int ptIESIdx = int(pointLight.iesProfileIndex);
        if (ptIESIdx >= 0)
        {
            attenuation *= SampleIESProfile(ptIESIdx, lightDirection, vec3(0.0, -1.0, 0.0));
        }
#endif

        vec3 diffuseResult = vec3(0);
        vec3 specularResult = vec3(0);
        DirectBRDF(brdfData, lightDirection, diffuseResult, specularResult);
        diffuseResult *= pointLight.color.rgb * pointLight.intensity * attenuation;
        specularResult *= pointLight.color.rgb * pointLight.intensity * attenuation;

        lightResult.directDiffuse += diffuseResult;
        lightResult.directSpecular += specularResult;
    }

    // Spot lights
    for (uint i = 0; i < uSpotLightCount; ++i)
    {
        SpotLightData spotLight = GetSpotLight(int(i));
        spotLight.color.rgb *= SampleSurfaceLightCookie(LIGHT_COOKIE_SPOT_OFFSET + int(i), brdfData.positionWS);
        vec3 lightDirection = spotLight.position.xyz - brdfData.positionWS;
        float distance = length(lightDirection);
        if (distance > spotLight.radius) continue;

        lightDirection /= distance;
        float attenuation = 1.0 - (distance / spotLight.radius);
        attenuation *= attenuation;

        float coneAngle = dot(normalize(spotLight.direction.xyz), normalize(lightDirection));
        if (coneAngle < cos(spotLight.outerConeAngle)) continue;

        float innerConeAngle = cos(spotLight.innerConeAngle);
        float outerConeAngle = cos(spotLight.outerConeAngle);
        float coneAttenuation = clamp((coneAngle - outerConeAngle) / (innerConeAngle - outerConeAngle), 0.0, 1.0);

        float shadowValue = SampleSpotShadowMapBRDF(brdfData.positionWS, brdfData.normal, lightDirection, punctualShadowMap, int(i));
        attenuation *= shadowValue;

#ifdef IES_PROFILE_ENABLED
        int spIESIdx = int(spotLight.iesProfileIndex);
        if (spIESIdx >= 0)
        {
            attenuation *= SampleIESProfile(spIESIdx, lightDirection, spotLight.direction.xyz)
                         * spotLight.iesIntensityScale;
        }
#endif

        vec3 diffuseResult = vec3(0);
        vec3 specularResult = vec3(0);
        DirectBRDF(brdfData, lightDirection, diffuseResult, specularResult);
        diffuseResult *= spotLight.color.rgb * spotLight.intensity * attenuation * coneAttenuation;
        specularResult *= spotLight.color.rgb * spotLight.intensity * attenuation * coneAttenuation;

        lightResult.directDiffuse += diffuseResult;
        lightResult.directSpecular += specularResult;
    }
#endif // TILE_LIGHT

    // ── RectLight (LTC) ──────────────────────────────────────────────────
    // 非 TILE_LIGHT 路径：全量遍历。TILE_LIGHT 路径已在上面分格内联处理。
#ifndef TILE_LIGHT
    {
        uint rectCount = GetRectLightCount();
        if (rectCount > 0u)
        {
            vec3 ltcF0 = mix(brdfData.fresnel0, brdfData.albedo, brdfData.metallic);
            vec3 ltcDiffColor = brdfData.albedo * (1.0 - brdfData.metallic);
            for (uint i = 0u; i < rectCount && i < uint(MAX_RECT_LIGHTS); ++i)
            {
                RectLightData rl = GetRectLight(int(i));
        rl.color_twoSided.rgb *= SampleSurfaceLightCookie(LIGHT_COOKIE_RECT_OFFSET + int(i), brdfData.positionWS);
                vec3 rectD = vec3(0.0);
                vec3 rectS = vec3(0.0);
                EvaluateRectLightLTC(
                    rl,
                    brdfData.normal, brdfData.viewDirection, brdfData.positionWS,
                    brdfData.roughness, ltcDiffColor, ltcF0,
                    rectD, rectS);
                uint shadowMetaIndex = rl.shadowMetaIndex;
                if (shadowMetaIndex != INVALID_SHADOW_INDEX)
                {
                    vec3 lightDirRect = normalize(rl.position_halfW.xyz - brdfData.positionWS);
                    float shadowVal = SampleRectShadowMapBRDF(brdfData.positionWS, brdfData.geometricNormal, lightDirRect, punctualShadowMap, int(i));
                    rectD *= shadowVal;
                    rectS *= shadowVal;
                }
                lightResult.directDiffuse  += rectD;
                lightResult.directSpecular += rectS;
            }
        }
    }
#endif // !TILE_LIGHT
}
