#ifndef VANS_TRANSMISSION_GLASS_SURFACE_GLSL
#define VANS_TRANSMISSION_GLASS_SURFACE_GLSL
#include "../../Common/TangentNormal.glsl"
#include "../../Common/CameraData.glsl"
#include "../../Common/VansDrawSubmission.glsl"
#define TILE_LIGHT
#include "../../Common/TileLightData.glsl"
#include "../../Common/CustomMaterialData.glsl"
#define VANS_WORLD_SHADOW_RECEIVER
#define VANS_SMOKE_RECEIVER
#include "../../Lights/LightsData.glsl"
#include "../../Atmosphere/AtmosphereViewCommon.glsl"
#include "../../Atmosphere/AtmosphereMediaComposition.glsl"
#include "../../Lighting/RectLightLTC.glsl"

#include "../../Common/SceneBackgroundQuery.glsl"
layout(set = 1, binding = 0) uniform sampler2D opaqueSceneColor;
layout(set = 1, binding = 2) uniform sampler2D opaqueDepth;
layout(set = 1, binding = 3) uniform sampler2DArray cascadeShadowMap;
layout(set = 1, binding = 4) uniform sampler2DShadow punctualShadowMap[PUNCTUAL_SHADOW_ATLAS_COUNT];
layout(set = 0, binding = 50) uniform sampler2D globalPBRTextures[];

#define FOREST_TEXTURE_TABLE
// @ForestSurface
layout(location = 0) in vec2 fragUV;
layout(location = 1) in vec3 positionWS;
layout(location = 2) in vec3 normalWS;
layout(location = 3) in vec3 tangentWS;
layout(location = 4) in vec3 bitangentWS;
layout(location = 5) in vec4 clipPos;


const int GLASS_REFRACTION_THIN = 0;
const int GLASS_REFRACTION_SCREEN_TRACE = 1;
const int GLASS_REFRACTION_ENVIRONMENT = 2;

struct GlassScreenQuery
{
    vec4 positionAndMinimumDistance;
    vec4 directionAndMaximumDistance;
    vec4 policy; // existing thin UV, refraction mode, screen confidence
    vec3 environmentRadiance;
};
struct GlassSurfaceEvaluation
{
    vec3 sourceRadiance;
    vec3 transmission;
    float coverage;
    float roughness;
    GlassScreenQuery query;
};

float DielectricF0FromIor(float ior)
{
    float f = (ior - 1.0) / max(ior + 1.0, 1e-4);
    return f * f;
}

vec3 SampleTextureOrWhite(int textureIndex, vec2 uv)
{
    if (textureIndex < 0) return vec3(1.0);
    return texture(globalPBRTextures[nonuniformEXT(textureIndex)], uv, MaterialMipBias).rgb;
}

float SampleTextureOrOne(int textureIndex, vec2 uv)
{
    if (textureIndex < 0) return 1.0;
    return texture(globalPBRTextures[nonuniformEXT(textureIndex)], uv, MaterialMipBias).r;
}

vec3 BuildNormal(vec3 N, vec3 T, vec3 B, int normalIndex, float normalScale)
{
    vec3 n = normalize(N);
    vec3 t = normalize(T - n * dot(n, T));
    float handedness = dot(cross(n, t), B) < 0.0 ? -1.0 : 1.0;
    vec3 b = normalize(cross(n, t)) * handedness;
    if (normalIndex < 0) return n;

    vec3 sampleN = VansDecodeTangentNormal(texture(globalPBRTextures[nonuniformEXT(normalIndex)], fragUV, MaterialMipBias).xyz);
    sampleN.xy *= normalScale;
    return normalize(mat3(t, b, n) * sampleN);
}

vec3 EvaluateEnvironmentReflection(vec3 P, vec3 N, vec3 V, vec3 reflectance, float roughness)
{
    vec3 R = reflect(-V, N);
    float lod = GetMipLevelFromRoughness(roughness);

    ReflectionProbeSample probe = SampleReflectionProbes(P, N, R, roughness);
    vec3 sky = SampleSkySpecularCube(PreConvSpecularEnvironment, R, lod);
    vec3 prefiltered = mix(sky, probe.specular, probe.coverage);
    return prefiltered * reflectance;
}

vec3 EvaluateDirectionalReflectance(vec3 N, vec3 V, vec3 F0, float roughness)
{
    float NoV = clamp(dot(N, V), 0.0, 1.0);
    vec3 F = fresnelSchlickRoughness(NoV, F0, roughness);
    vec2 envBRDF = texture(BRDFLUT, vec2(NoV, 1.0 - roughness)).rg;
    return F * envBRDF.x + envBRDF.y;
}

vec3 SampleTransmissionFallback(vec3 P, vec3 N, vec3 V, float ior, float roughness, out vec3 rayDirection)
{
    rayDirection = refract(-V, N, 1.0 / max(ior, 1.0001));
    if (dot(rayDirection, rayDirection) < 1e-5)
        rayDirection = reflect(-V, N);
    rayDirection = normalize(rayDirection);

    float lod = GetMipLevelFromRoughness(roughness);
    ReflectionProbeSample probe = SampleReflectionProbes(P, N, rayDirection, roughness);
    vec3 sky = SampleSkySpecularCube(PreConvSpecularEnvironment, rayDirection, lod);
    return mix(sky, probe.specular, probe.coverage);
}

float ReconstructLinearDepth(vec2 uv, float deviceDepth)
{
    if (deviceDepth >= 0.99999) return FarPlane;
    vec2 ndc = uv * 2.0 - 1.0;
    ndc.y = -ndc.y;
    vec4 viewPosition = InverseProjectionMatrix * vec4(ndc, deviceDepth, 1.0);
    viewPosition /= max(abs(viewPosition.w), 1e-6);
    return max(-viewPosition.z, 0.0);
}

float RaySceneDepthDelta(vec3 startSS, vec3 endSS, float t, out vec2 uv)
{
    uv = mix(startSS.xy, endSS.xy, t);
    float invDepth = mix(1.0 / max(startSS.z, 1e-5), 1.0 / max(endSS.z, 1e-5), t);
    float rayDepth = 1.0 / max(invDepth, 1e-5);
    float sceneDepth = ReconstructLinearDepth(uv, textureLod(opaqueDepth, uv, 0.0).r);
    return rayDepth - sceneDepth;
}

bool TraceOpaqueScene(
    vec3 startWS, vec3 directionWS, float maxDistance, float thicknessTolerance,
    out vec2 hitUV, out float hitConfidence)
{
    hitConfidence = 0.0;
    vec3 startSS;
    vec3 endSS;
    if (!HiZ_ProjectToScreenChecked(ViewMatrix, ProjectionMatrix, startWS, startSS) ||
        !HiZ_ProjectToScreenChecked(ViewMatrix, ProjectionMatrix, startWS + directionWS * maxDistance, endSS))
        return false;

    vec2 rayUV = endSS.xy - startSS.xy;
    float pixelSpan = length(rayUV * ScreenParams.xy);
    int stepCount = int(clamp(ceil(pixelSpan / 6.0), 8.0, 48.0));
    float previousDelta = -1.0;
    float previousT = 0.0;

    for (int stepIndex = 1; stepIndex <= stepCount; ++stepIndex)
    {
        float t = float(stepIndex) / float(stepCount);
        vec2 uv = startSS.xy + rayUV * t;
        if (any(lessThanEqual(uv, vec2(0.001))) || any(greaterThanEqual(uv, vec2(0.999))))
            return false;

        vec2 sampledUV;
        float delta = RaySceneDepthDelta(startSS, endSS, t, sampledUV);
        if (delta >= 0.0 && previousDelta < 0.0)
        {
            float lowT = previousT;
            float highT = t;
            for (int refineIndex = 0; refineIndex < 5; ++refineIndex)
            {
                float midT = (lowT + highT) * 0.5;
                vec2 refineUV;
                float refineDelta = RaySceneDepthDelta(startSS, endSS, midT, refineUV);
                if (refineDelta >= 0.0) highT = midT;
                else lowT = midT;
            }

            float hitDelta = RaySceneDepthDelta(startSS, endSS, highT, hitUV);
            float sceneDepth = ReconstructLinearDepth(hitUV, textureLod(opaqueDepth, hitUV, 0.0).r);
            float tolerance = max(thicknessTolerance, sceneDepth * 0.002);
            float edge = min(min(hitUV.x, hitUV.y), min(1.0 - hitUV.x, 1.0 - hitUV.y));
            hitConfidence = smoothstep(0.0, 0.04, edge) *
                (1.0 - smoothstep(tolerance, tolerance * 4.0, abs(hitDelta)));
            return true;
        }
        previousDelta = delta;
        previousT = t;
    }
    return false;
}

float SceneColorLod(float roughness)
{
    return roughness * roughness * float(max(textureQueryLevels(opaqueSceneColor) - 1, 0));
}

vec3 ApplyScreenSpaceReflection(vec3 environmentReflection, vec3 N, vec3 V, float roughness)
{
    if (roughness >= 0.55) return environmentReflection;

    vec3 reflectionDirection = normalize(reflect(-V, N));
    vec2 hitUV;
    float hitConfidence;
    float startBias = max(0.01, length(positionWS - cameraPosition.xyz) * 0.0005);
    float maxDistance = min(FarPlane * 0.8, 80.0);
    if (!TraceOpaqueScene(positionWS + reflectionDirection * startBias, reflectionDirection,
                          maxDistance, 0.12 + roughness * 0.4, hitUV, hitConfidence))
        return environmentReflection;

    vec3 screenReflection = textureLod(opaqueSceneColor, hitUV, SceneColorLod(roughness)).rgb;
    float edge = min(min(hitUV.x, hitUV.y), min(1.0 - hitUV.x, 1.0 - hitUV.y));
    float confidence = hitConfidence * smoothstep(0.0, 0.08, edge) *
        (1.0 - smoothstep(0.35, 0.55, roughness));
    return mix(environmentReflection, screenReflection, confidence);
}

void SampleScreenTransmission(
    vec3 P, vec3 N, vec3 V, float ior, float roughness, float thickness,
    float distortionStrength, int refractionMode, out vec3 rayDirection, out GlassScreenQuery query)
{
    vec3 environment = SampleTransmissionFallback(P, N, V, ior, roughness, rayDirection);
    query.positionAndMinimumDistance = vec4(P, 0.0);
    query.directionAndMaximumDistance = vec4(rayDirection, 0.0);
    query.policy = vec4(0.0, 0.0, float(refractionMode), 0.0);
    query.environmentRadiance = environment;
    if (refractionMode == GLASS_REFRACTION_ENVIRONMENT)
        return;

    float travelScale = max(distortionStrength, 0.0);
    float surfaceBias = max(0.005, length(P - cameraPosition.xyz) * 0.00025);
    vec3 screenRayDirection = normalize(mix(-V, rayDirection, travelScale));
    vec3 projectedExit;
    float projectedDistance = max(surfaceBias, thickness * max(travelScale, 0.001));
    query.positionAndMinimumDistance = vec4(P, surfaceBias);
    query.directionAndMaximumDistance = vec4(screenRayDirection,
        refractionMode == GLASS_REFRACTION_SCREEN_TRACE
            ? min(FarPlane * 0.8, max(20.0, thickness * 128.0)) : FarPlane * 0.8);
    bool hasScreenSample = HiZ_ProjectToScreenChecked(
        ViewMatrix, ProjectionMatrix, P + screenRayDirection * projectedDistance, projectedExit);
    vec2 sampleUV = projectedExit.xy;
    hasScreenSample = hasScreenSample && all(greaterThan(sampleUV, vec2(0.001))) &&
        all(lessThan(sampleUV, vec2(0.999)));

    if (refractionMode == GLASS_REFRACTION_SCREEN_TRACE)
    {
        float maxDistance = min(FarPlane * 0.8, max(20.0, thickness * 128.0));
        vec2 tracedUV;
        float traceConfidence;
        if (TraceOpaqueScene(P + screenRayDirection * surfaceBias, screenRayDirection,
            maxDistance, 0.1 + thickness * 0.25 + roughness * 0.35,
            tracedUV, traceConfidence))
        {
            sampleUV = mix(sampleUV, tracedUV, traceConfidence);
            hasScreenSample = true;
        }
    }

    if (!hasScreenSample) return;

    // Thin mode is the existing projected-exit image distortion model: after
    // travelling through the thin shell, continue on that screen ray. Using
    // the infinite refracted entry ray here would reject every deeper sample
    // at the very UV that this mode has always selected.
    if (refractionMode == GLASS_REFRACTION_THIN)
    {
        vec3 exitPosition = P+screenRayDirection*projectedDistance;
        query.positionAndMinimumDistance.xyz = exitPosition;
        query.directionAndMaximumDistance.xyz = normalize(exitPosition-cameraPosition.xyz);
    }
    vec3 opaqueEndpoint = CameraWorldPositionFromDeviceDepth(sampleUV,textureLod(opaqueDepth,sampleUV,0.0).r);
    float opaqueDistance = dot(opaqueEndpoint-query.positionAndMinimumDistance.xyz,query.directionAndMaximumDistance.xyz);
    if (opaqueDistance > surfaceBias && !isnan(opaqueDistance) && !isinf(opaqueDistance))
        query.directionAndMaximumDistance.w = min(query.directionAndMaximumDistance.w,opaqueDistance);

    float edge = min(min(sampleUV.x, sampleUV.y), min(1.0 - sampleUV.x, 1.0 - sampleUV.y));
    float screenConfidence = smoothstep(0.0, 0.06, edge) * (1.0 - smoothstep(0.7, 1.0, roughness));
    query.policy.xy = sampleUV;
    query.policy.w = screenConfidence;
    return;
}

void EvaluateMedium(
    vec3 attenuationColor, float attenuationDistance, vec3 scatteringColor,
    float scatteringStrength, float opticalPath, vec3 incidentDirection,
    out vec3 transmittance, out vec3 inScattering)
{
    vec3 sigmaA = vec3(0.0);
    if (attenuationDistance > 0.0)
        sigmaA = -log(clamp(attenuationColor, vec3(1e-4), vec3(1.0))) / attenuationDistance;

    vec3 sigmaS = max(scatteringColor, vec3(0.0)) * max(scatteringStrength, 0.0);
    vec3 sigmaT = sigmaA + sigmaS;
    transmittance = exp(-sigmaT * max(opticalPath, 0.0));

    vec3 singleScatteringAlbedo = sigmaS / max(sigmaT, vec3(1e-5));
    vec3 incident = SampleSkyDiffuseCube(PreConvDiffuseEnvironment, -incidentDirection);
    inScattering = incident * (vec3(1.0) - transmittance) * singleScatteringAlbedo;
}

void AccumulatePunctualBRDF(
    BRDFData brdf, vec3 L, vec3 radiance, float visibility, float transmission,
    inout vec3 diffuse, inout vec3 specular)
{
    vec3 localDiffuse = vec3(0.0);
    vec3 localSpecular = vec3(0.0);
    DirectBRDF(brdf, L, localDiffuse, localSpecular);
    diffuse += localDiffuse * radiance * visibility * (1.0 - transmission);
    specular += localSpecular * radiance * visibility;
}

void EvaluateDirectLighting(BRDFData brdf, float transmission, out vec3 diffuse, out vec3 specular)
{
    diffuse = vec3(0.0);
    specular = vec3(0.0);
    float viewDepth = abs((ViewMatrix * vec4(brdf.positionWS, 1.0)).z);
    float directionShadow = SampleCascadeShadow(
        brdf.positionWS, brdf.normal, cascadeShadowMap, viewDepth) * SmokeSunVisibility(brdf.positionWS);
    AccumulatePunctualBRDF(
        brdf, normalize(uDirectionLight.direction.xyz),
        uDirectionLight.color.rgb * uDirectionLight.intensity * SampleSurfaceLightCookie(0, brdf.positionWS),
        directionShadow, transmission, diffuse, specular);

    TileLightHeader tileHeader = GetFragTileLightHeader();
    for (TileLightIterator tileIndex = GetTilePointLights(tileHeader); AdvanceTileLight(tileIndex);)
    {
        uint lightIndex = tileIndex.lightIndex;
        PointLightData light = GetPointLight(int(lightIndex));
        light.color.rgb *= SampleSurfaceLightCookie(1 + int(lightIndex), brdf.positionWS);
        vec3 L = light.position.xyz - brdf.positionWS;
        float distanceToLight = length(L);
        if (distanceToLight <= 1e-5 || distanceToLight > light.radius) continue;
        L /= distanceToLight;
        float attenuation = 1.0 - distanceToLight / max(light.radius, 1e-4);
        attenuation *= attenuation;
        uint shadowIndex = light.shadowMetaIndex;
        float visibility = shadowIndex != INVALID_SHADOW_INDEX
            ? SamplePointShadowMapBRDF(brdf.positionWS, brdf.normal, L, punctualShadowMap, int(lightIndex))
            : 1.0;
        AccumulatePunctualBRDF(brdf, L, light.color.rgb * light.intensity * attenuation,
            visibility, transmission, diffuse, specular);
    }

    for (TileLightIterator tileIndex = GetTileSpotLights(tileHeader); AdvanceTileLight(tileIndex);)
    {
        uint lightIndex = tileIndex.lightIndex;
        SpotLightData light = GetSpotLight(int(lightIndex));
        light.color.rgb *= SampleSurfaceLightCookie(LIGHT_COOKIE_SPOT_OFFSET + int(lightIndex), brdf.positionWS);
        vec3 L = light.position.xyz - brdf.positionWS;
        float distanceToLight = length(L);
        if (distanceToLight <= 1e-5 || distanceToLight > light.radius) continue;
        L /= distanceToLight;
        float coneAngle = dot(normalize(light.direction.xyz), L);
        float outerCone = cos(light.outerConeAngle);
        if (coneAngle < outerCone) continue;
        float innerCone = cos(light.innerConeAngle);
        float coneAttenuation = clamp((coneAngle - outerCone) / max(innerCone - outerCone, 1e-4), 0.0, 1.0);
        float attenuation = 1.0 - distanceToLight / max(light.radius, 1e-4);
        attenuation *= attenuation;
        uint shadowIndex = light.shadowMetaIndex;
        float visibility = shadowIndex != INVALID_SHADOW_INDEX
            ? SampleSpotShadowMapBRDF(brdf.positionWS, brdf.normal, L, punctualShadowMap, int(lightIndex))
            : 1.0;
        AccumulatePunctualBRDF(brdf, L,
            light.color.rgb * light.intensity * attenuation * coneAttenuation,
            visibility, transmission, diffuse, specular);
    }

#ifndef VANS_NO_RECT_LIGHT
    for (TileLightIterator tileIndex = GetTileRectLights(tileHeader); AdvanceTileLight(tileIndex);)
    {
        uint lightIndex = tileIndex.lightIndex;
        RectLightData light = GetRectLight(int(lightIndex));
        if (!RectLightAffectsPosition(light, brdf.positionWS) ||
            !RectLightMayReachReceiverSide(light, brdf.positionWS, brdf.normal)) continue;
        light.color_twoSided.rgb *= SampleSurfaceLightCookie(LIGHT_COOKIE_RECT_OFFSET + int(lightIndex), brdf.positionWS);
        vec3 rectDiffuse = vec3(0.0);
        vec3 rectSpecular = vec3(0.0);
        EvaluateRectLightLTC(light, brdf.normal, brdf.viewDirection, brdf.positionWS,
            brdf.roughness, brdf.albedo * (1.0 - transmission), brdf.fresnel0,
            rectDiffuse, rectSpecular);
        uint shadowIndex = light.shadowMetaIndex;
        float visibility = 1.0;
        if (shadowIndex != INVALID_SHADOW_INDEX)
        {
            vec3 L = normalize(light.position_halfW.xyz - brdf.positionWS);
            visibility = SampleRectShadowMapBRDF(
                brdf.positionWS, brdf.geometricNormal, L, punctualShadowMap, int(lightIndex));
        }
        diffuse += rectDiffuse * visibility;
        specular += rectSpecular * visibility;
    }
#endif
}

void EvaluateGlassSurface(bool evaluateOptics, out GlassSurfaceEvaluation surface)
{
    VansDrawData drawData = VansGetDrawData();
    CustomMaterialPayload payload = customMaterialDataBuffer.materials[drawData.materialIndex];

    float roughnessFactor = payload.values[1].x;
    float transmission = clamp(payload.values[1].y, 0.0, 1.0);
    float ior = max(payload.values[1].z, 1.0001);
    float thicknessFactor = max(payload.values[1].w, 0.0);
    vec3 attenuationColor = payload.values[2].rgb;
    float attenuationDistance = max(payload.values[2].a, 0.0);
    float normalScale = payload.values[3].x;
    float refractionStrength = clamp(payload.values[3].y, 0.0, 1.0);
    float reflectionStrength = clamp(payload.values[3].z, 0.0, 1.0);
    int refractionMode = clamp(int(round(payload.values[3].w)), GLASS_REFRACTION_THIN, GLASS_REFRACTION_ENVIRONMENT);
    vec3 scatteringColor = max(payload.values[4].rgb, vec3(0.0));
    float scatteringStrength = max(payload.values[4].a, 0.0);

    int baseColorIndex = payload.textureIndices.x;
    int normalIndex = payload.textureIndices.y;
    int roughnessIndex = payload.textureIndices.z;
    int thicknessIndex = payload.textureIndices.w;
    int reflectionIndex = int(round(payload.values[5].x));

    vec3 N = BuildNormal(normalWS, tangentWS, bitangentWS, normalIndex, normalScale);
    vec3 V = normalize(cameraPosition.xyz - positionWS);
    if (dot(N, V) < 0.0) N = -N;

    vec4 baseColorSample = baseColorIndex < 0 ? vec4(1.0) :
        texture(globalPBRTextures[nonuniformEXT(baseColorIndex)], fragUV, MaterialMipBias);
    SurfaceData data = ForestSurface(drawData.materialIndex, fragUV, positionWS, baseColorSample.rgb,
        roughnessFactor, baseColorSample.a, 1.0);
    vec3 baseColor = data.baseColor;
    roughnessFactor = data.roughness;
    if (payload.values[7].x > 0.5)
    {
        if (!evaluateOptics) return;
        surface.sourceRadiance = baseColor;
        surface.transmission = vec3(0.0);
        surface.coverage = data.opacity;
        surface.roughness = 1.0;
        surface.query.positionAndMinimumDistance = vec4(positionWS, 0.0);
        surface.query.directionAndMaximumDistance = vec4(-V, 0.0);
        surface.query.policy = vec4(0.0, 0.0, float(GLASS_REFRACTION_ENVIRONMENT), 0.0);
        surface.query.environmentRadiance = vec3(0.0);
        return;
    }
    float roughness = clamp(roughnessFactor * SampleTextureOrOne(roughnessIndex, fragUV), 0.045, 1.0);
    float thickness = thicknessFactor * SampleTextureOrOne(thicknessIndex, fragUV);
    vec3 reflectionMask = clamp(SampleTextureOrWhite(reflectionIndex, fragUV), vec3(0.0), vec3(1.0));
    vec3 F0 = vec3(DielectricF0FromIor(ior));
    if (payload.values[5].z > 0.5)
    {
        F0 = VansPbrDielectricF0(VansResolvePbrSpecular(payload.values[5].y, reflectionMask.g));
        if (payload.values[5].y < 0.0) reflectionMask = vec3(reflectionMask.r);
    }
    vec3 localReflectionStrength = reflectionStrength * reflectionMask;
    vec3 reflectance = EvaluateDirectionalReflectance(N, V, F0, roughness);

#ifdef VANS_GLASS_FIXED_LIGHTING_MIP
    // Capture uses explicit lighting lookups after these material derivatives.
    if (!evaluateOptics) return;
#endif

    BRDFData brdf;
    brdf.albedo = baseColor;
    brdf.normal = N;
    brdf.geometricNormal = normalize(normalWS);
    brdf.roughness = roughness;
    brdf.metallic = 0.0;
    brdf.ao = 1.0;
    brdf.fresnel0 = F0;
    brdf.viewDirection = V;
    brdf.positionWS = positionWS;
    brdf.indirectDiffuse = vec3(0.0);
    brdf.indirectSpecular = vec4(0.0);

    vec3 directDiffuse;
    vec3 directSpecular;
    EvaluateDirectLighting(brdf, transmission, directDiffuse, directSpecular);
    directSpecular *= localReflectionStrength;

#ifndef VANS_GLASS_FIXED_LIGHTING_MIP
    if (!evaluateOptics) return;
#endif

    vec3 reflectedFraction = clamp(reflectance, vec3(0.0), vec3(1.0)) * localReflectionStrength;
    vec3 transmittedFraction = (vec3(1.0) - reflectedFraction) * transmission;
    vec3 diffuseFraction = (vec3(1.0) - reflectedFraction) * (1.0 - transmission);

    vec3 reflection = EvaluateEnvironmentReflection(positionWS, N, V, reflectance, roughness);
    reflection = ApplyScreenSpaceReflection(reflection, N, V, roughness);
    reflection *= localReflectionStrength;

    // 纯 alpha 表面不透射材质内部的光，不应生成折射射线或采样无贡献的介质。
    // 这也让无效折射方向无法污染共享的多层捕获；覆盖率仍由原纹理决定。
    GlassScreenQuery query = GlassScreenQuery(vec4(positionWS, 0.0), vec4(-V, 0.0),
        vec4(0.0, 0.0, float(GLASS_REFRACTION_ENVIRONMENT), 0.0), vec3(0.0));
    vec3 mediumTransmittance = vec3(1.0);
    vec3 inScattering = vec3(0.0);
    if (transmission > 0.0)
    {
        vec3 refractedDirection;
        SampleScreenTransmission(
            positionWS, N, V, ior, roughness, thickness,
            refractionStrength, refractionMode, refractedDirection, query);

        float NoT = max(abs(dot(N, refractedDirection)), 0.1);
        float opticalPath = thickness / NoT;
        EvaluateMedium(attenuationColor, attenuationDistance, scatteringColor,
            scatteringStrength, opticalPath, refractedDirection,
            mediumTransmittance, inScattering);
    }

    vec3 environmentDiffuse = SampleSkyDiffuseCube(PreConvDiffuseEnvironment, N) * baseColor * diffuseFraction;
    int emissiveIndex = int(round(payload.values[5].w));
    vec3 emissive = max(payload.values[6].rgb, vec3(0.0)) * max(payload.values[6].a, 0.0) *
        SampleTextureOrWhite(emissiveIndex, fragUV);
    surface.sourceRadiance = environmentDiffuse + reflection + inScattering * transmittedFraction + directDiffuse + directSpecular + emissive;
    surface.transmission = baseColor * mediumTransmittance * transmittedFraction;
    surface.coverage = data.opacity;
    surface.roughness = roughness;
    surface.query = query;
}

#endif
