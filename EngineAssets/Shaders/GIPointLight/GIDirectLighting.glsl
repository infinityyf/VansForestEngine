#ifndef VANS_GI_DIRECT_LIGHTING_GLSL
#define VANS_GI_DIRECT_LIGHTING_GLSL
#include "../Lights/LightCookie.glsl"
#include "../Lights/RectLightEmission.glsl"
#include "../Lighting/RectLightGeometry.glsl"

float FetchGICascadeDepth(sampler2D shadowMap, ivec2 texel)
{
    ivec2 size = textureSize(shadowMap, 0);
    return texelFetch(shadowMap, clamp(texel, ivec2(0), size - ivec2(1)), 0).r;
}

float CompareGICascadeReceiverTexel(sampler2D shadowMap, ivec2 texel,
    CascadeReceiver receiver, ivec2 size)
{
    texel = clamp(texel, ivec2(0), size - 1);
    float reference = CascadeReceiverDepth(receiver,
        vec2(texel) + 0.5 - receiver.projection.uv * vec2(size));
    return FetchGICascadeDepth(shadowMap, texel) < reference ? 0.0 : 1.0;
}

float CompareGICascadeDepthBilinear(sampler2D shadowMap, vec2 texelPosition, CascadeReceiver receiver)
{
    ivec2 size = textureSize(shadowMap, 0);
    ivec2 base = ivec2(floor(texelPosition - 0.5));
    vec2 f = fract(texelPosition - 0.5);
    float a = CompareGICascadeReceiverTexel(shadowMap, base, receiver, size);
    float b = CompareGICascadeReceiverTexel(shadowMap, base + ivec2(1, 0), receiver, size);
    float c = CompareGICascadeReceiverTexel(shadowMap, base + ivec2(0, 1), receiver, size);
    float d = CompareGICascadeReceiverTexel(shadowMap, base + ivec2(1, 1), receiver, size);
    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}

// The GI pass binds one cascade layer as sampler2D.  Use a compact, stable PCF
// here instead of filtering R32 depth and comparing the interpolated value.
float SampleGICascadeShadow(vec3 positionWS, vec3 normalWS, sampler2D shadowMap)
{
    const int cascadeIdx = RAYTRACING_CASCADE_INDEX;
    ivec2 size = textureSize(shadowMap, 0);
    CascadeReceiver receiver = BuildCascadeReceiver(positionWS, normalWS, cascadeIdx, size);
    CascadeProjection p = receiver.projection;
    if (p.valid <= 0.0)
        return 1.0;

    float radiusTexels = min(max(uDirectionLight.cascadeFilterRadius[cascadeIdx] * 0.1, 1.0), 2.0);
    float confidence = CascadeFootprintConfidence(p.uv, size, radiusTexels);
    if (confidence <= 0.0)
        return 1.0;

    const int sampleCount = 8;
    float visibility = 0.0;
    for (int i = 0; i < sampleCount; ++i)
    {
        vec2 disk = RotateCascadeDiskSample(CascadeDiskSample(i, sampleCount, true), cascadeIdx);
        vec2 texelPosition = p.uv * vec2(size) + disk * radiusTexels;
        visibility += CompareGICascadeDepthBilinear(shadowMap, texelPosition, receiver);
    }
    return mix(1.0, visibility / float(sampleCount), confidence);
}


#ifdef VANS_GI_WORLD_LIGHT_INDEX
struct GILocalLightQuery
{
    uvec3 rows;
    uint activeWords;
    bool indexed;
};

GILocalLightQuery GI_QueryLocalLights(vec3 position)
{
    GILocalLightQuery query;
    query.indexed=uGIWorldLightOriginEnabled.w>0.0 && !any(isnan(position)) && !any(isinf(position));
    query.activeWords=0u;
    query.rows=uvec3(0u);
    if(query.indexed)
    {
        uvec3 cell=uvec3(clamp((position-uGIWorldLightOriginEnabled.xyz)*uGIWorldLightScale.xyz,
            vec3(0.0),vec3(63.0)));
        query.rows=(uvec3(0,64,128)+cell)*24u;
        query.activeWords=uGIWorldLightMasks[query.rows.x] & uGIWorldLightMasks[query.rows.y] &
            uGIWorldLightMasks[query.rows.z];
    }
    return query;
}

struct GILocalLightCursor
{
    uint words;
    uint entries;
    uint base;
    uint firstWord;
};
GILocalLightCursor GI_LocalLightCursor(GILocalLightQuery query,uint firstWord,uint wordCount)
{
    uint words=((1u<<wordCount)-1u) << firstWord;
    return GILocalLightCursor(query.activeWords & words,0u,0u,firstWord);
}

uint GI_NextLocalLight(GILocalLightQuery query,inout GILocalLightCursor cursor)
{
    if(!query.indexed) return cursor.base++;
    while(cursor.entries==0u)
    {
        if(cursor.words==0u) return 0xffffffffu;
        uint word=uint(findLSB(cursor.words));
        cursor.words&=cursor.words-1u;
        cursor.base=(word-cursor.firstWord)*32u;
        uint column=word+1u;
        cursor.entries=uGIWorldLightMasks[query.rows.x+column] & uGIWorldLightMasks[query.rows.y+column] &
            uGIWorldLightMasks[query.rows.z+column];
    }
    uint localIndex=uint(findLSB(cursor.entries));
    cursor.entries&=cursor.entries-1u;
    return cursor.base+localIndex;
}

#endif

uint CalculateDirectDiffuse(vec3 positionWS, vec3 normalWS, float footprintMeters, sampler2DArray rectEmission, sampler2D shadowMap, sampler2DShadow punctualShadowMap[PUNCTUAL_SHADOW_ATLAS_COUNT], vec4 surfaceAlbedoRoughness, inout vec3 diffuseResult)
{
    diffuseResult = vec3(0.0);
    vec3 albedo = clamp(surfaceAlbedoRoughness.rgb, vec3(0.0), vec3(1.0));
    vec3 samplePos = positionWS;
#ifdef VANS_GI_WORLD_LIGHT_INDEX
    GILocalLightQuery query=GI_QueryLocalLights(samplePos);
#endif

    // GI stores outgoing diffuse radiance, including the Lambert albedo / PI term.
    float dirNoL = max(dot(normalWS, uDirectionLight.direction.xyz), 0.0);
    float dirShadow = SampleGICascadeShadow(samplePos, normalWS, shadowMap);
    vec3 directionalIrradiance =
        uDirectionLight.color.rgb * uDirectionLight.intensity * SampleLightCookie(0, samplePos, footprintMeters);
#ifdef GI_WORLD_ENABLED
    // 确认没有太阳贡献时无需世界查询。未知遮挡不能作为有效黑色写入主历史。
    if(dirNoL>0.0 && dirShadow>0.0 && any(greaterThan(directionalIrradiance*albedo,vec3(0))))
    {
        vec3 queryOrigin=samplePos+normalWS*max(gwGrid.x*.75,0.01);
        float queryDistance=GIWorldEnvironmentDistance(queryOrigin);
        GIWorldHit worldSun=GIWorldTrace(queryOrigin,normalize(uDirectionLight.direction.xyz),0.001,queryDistance,true);
        if(!worldSun.valid)return worldSun.failure;
        dirShadow=min(dirShadow,worldSun.t<queryDistance?0.0:worldSun.transmission);
    }
#endif
    diffuseResult += dirNoL * directionalIrradiance * dirShadow * albedo * INV_PI;

#ifdef VANS_GI_WORLD_LIGHT_INDEX
    GILocalLightCursor points=GI_LocalLightCursor(query,0u,uint(LIGHT_MAX_POINT_COUNT / 32));
    for (uint lightIndex=GI_NextLocalLight(query,points);lightIndex<uPointLightCount;
         lightIndex=GI_NextLocalLight(query,points))
#else
    for (uint lightIndex = 0u; lightIndex < uPointLightCount; ++lightIndex)
#endif
    {
        PointLightData pointLight = GetPointLight(int(lightIndex));
        vec3 lightDirection = pointLight.position.xyz - samplePos;
        float distance = length(lightDirection);
        if (pointLight.radius <= 1e-5 || distance >= pointLight.radius)
            continue;

        lightDirection /= max(distance, 1e-5);
        float attenuation = 1.0 - (distance / pointLight.radius);
        attenuation *= attenuation;
        attenuation *= SamplePointShadowMapBRDF(
            samplePos, normalWS, lightDirection, punctualShadowMap, int(lightIndex));

        attenuation *= SampleLightCookie(1 + int(lightIndex), samplePos, footprintMeters);
        float noL = max(dot(normalWS, lightDirection), 0.0);
        diffuseResult += noL * pointLight.color.rgb * pointLight.intensity * attenuation * albedo * INV_PI;
    }

#ifdef VANS_GI_WORLD_LIGHT_INDEX
    GILocalLightCursor spots=GI_LocalLightCursor(query,0u+uint(LIGHT_MAX_POINT_COUNT / 32),uint(LIGHT_MAX_SPOT_COUNT / 32));
    for (uint lightIndex=GI_NextLocalLight(query,spots);lightIndex<uSpotLightCount;
         lightIndex=GI_NextLocalLight(query,spots))
#else
    for (uint lightIndex = 0u; lightIndex < uSpotLightCount; ++lightIndex)
#endif
    {
        SpotLightData spotLight = GetSpotLight(int(lightIndex));
        vec3 lightDirection = spotLight.position.xyz - samplePos;
        float distance = length(lightDirection);
        if (spotLight.radius <= 1e-5 || distance >= spotLight.radius)
            continue;

        lightDirection /= max(distance, 1e-5);
        float attenuation = 1.0 - (distance / spotLight.radius);
        attenuation *= attenuation;

        float coneAngle = dot(normalize(spotLight.direction.xyz), lightDirection);
        if (coneAngle < cos(spotLight.outerConeAngle))
            continue;

        attenuation *= SampleSpotShadowMapBRDF(
            samplePos, normalWS, lightDirection, punctualShadowMap, int(lightIndex));

        float innerConeAngle = cos(spotLight.innerConeAngle);
        float outerConeAngle = cos(spotLight.outerConeAngle);
        float coneAttenuation = clamp((coneAngle - outerConeAngle) / max(innerConeAngle - outerConeAngle, 1e-5), 0.0, 1.0);

        attenuation *= SampleLightCookie(LIGHT_COOKIE_SPOT_OFFSET + int(lightIndex), samplePos, footprintMeters);
        float noL = max(dot(normalWS, lightDirection), 0.0);
        diffuseResult += noL * spotLight.color.rgb * spotLight.intensity * attenuation * coneAttenuation * albedo * INV_PI;
    }

#ifndef VANS_NO_RECT_LIGHT
    // GI 命中与 raster 共用归一化 diffuse 矩形积分和窗口；材质反射率单独应用。
#ifdef VANS_GI_WORLD_LIGHT_INDEX
    GILocalLightCursor rectangles=GI_LocalLightCursor(query,0u+uint(LIGHT_MAX_POINT_COUNT / 32)+uint(LIGHT_MAX_SPOT_COUNT / 32),uint(LIGHT_MAX_RECT_COUNT / 32));
    for (uint lightIndex=GI_NextLocalLight(query,rectangles);lightIndex<GetRectLightCount();
         lightIndex=GI_NextLocalLight(query,rectangles))
#else
    for (uint lightIndex = 0u; lightIndex < GetRectLightCount(); ++lightIndex)
#endif
    {
        RectLightData rectLight = GetRectLight(int(lightIndex));
        vec3 toLight = rectLight.position_halfW.xyz - samplePos;
        float distanceSquared = dot(toLight, toLight);
        float range = rectLight.right_range.w;
        if (distanceSquared >= range * range || distanceSquared <= 1e-6)
            continue;

        float distance = sqrt(distanceSquared);
        vec3 lightDirection = toLight / distance;
        float lightFacing = dot(rectLight.normal_halfH.xyz, -lightDirection);
        if (rectLight.color_twoSided.w > 0.5)
            lightFacing = abs(lightFacing);
        if (lightFacing <= 0.0)
            continue;

        float geometry = RectLightDiffuseGeometry(rectLight, normalWS, samplePos);
        if (geometry <= 0.0) continue;
        float rangeFade = RectLightRangeWindow(distanceSquared, range);
        float shadow = SampleRectShadowMapBRDF(samplePos, normalWS, lightDirection,
            punctualShadowMap, int(lightIndex));
        vec3 emissionTint = vec3(1.0);
        if (rectLight.textureSlot >= 0.0)
        {
            float emissionSolidAngle;
            vec2 uv = ComputeRectLightIrradianceUV(rectLight, samplePos, emissionSolidAngle);
            float lod = clamp(RectLightEmissionBaseLod(emissionSolidAngle) + rectLight.texLodBias,
                0.0, float(textureQueryLevels(rectEmission) - 1));
            emissionTint = textureLod(rectEmission, vec3(uv, rectLight.textureSlot), lod).rgb;
        }
        shadow *= SampleLightCookie(LIGHT_COOKIE_RECT_OFFSET + int(lightIndex), samplePos, footprintMeters);
        // geometry 已是 E/pi；相同发光量与窗口仅应用一次。
        diffuseResult += emissionTint * rectLight.color_twoSided.rgb *
            rectLight.up_intensity.w * geometry * rangeFade * shadow * albedo;
    }
#endif
    return 0u;
}
#endif
