#ifndef BRDF_VEGETATION_INCLUDED
#define BRDF_VEGETATION_INCLUDED

#include "../Common/Common.glsl"
#include "BRDFData.glsl"

// 薄叶反射和透射共用一次衰减与阴影。传入的 irradiance 已包含两者。
struct VegetationParams
{
    vec3 reflectionWeight;
    vec3 transmissionColor;
    float wrap;
    float scatterAlpha2;
    float specularScale;
};

void AddVegetationLight(BRDFData brdf, VegetationParams veg, vec3 L, vec3 irradiance,
                        inout LightResult result)
{
    vec3 diffuse = vec3(0.0), specular = vec3(0.0);
    DirectBRDF(brdf, L, diffuse, specular);
    float width = 1.0 + veg.wrap;
    float wrapNoL = max(veg.wrap - dot(brdf.normal, L), 0.0) / (width * width);
    float x = clamp(-dot(brdf.viewDirection, L), 0.0, 1.0);
    float d = (x * veg.scatterAlpha2 - x) * x + 1.0;
    float scatter = veg.scatterAlpha2 / max(PI * d * d, 1e-4);
    result.directDiffuse += (diffuse * veg.reflectionWeight +
                             veg.transmissionColor * (wrapNoL * scatter)) * irradiance;
    result.directSpecular += specular * veg.specularScale * irradiance;
}

void CalculateDirectLight_Vegetation(BRDFData brdfData, VegetationParams veg,
                                     sampler2DShadow punctualShadowMap[PUNCTUAL_SHADOW_ATLAS_COUNT],
                                     float directionalShadow,
                                     inout LightResult lightResult)
{
    lightResult.directDiffuse  = vec3(0);
    lightResult.directSpecular = vec3(0);
    TileLightHeader tile = GetFragTileLightHeader();

    {
        vec3 lightEnergy =
            uDirectionLight.color.rgb * uDirectionLight.intensity * SampleSurfaceLightCookie(0, brdfData.positionWS);
        AddVegetationLight(brdfData, veg, normalize(uDirectionLight.direction.xyz),
                           directionalShadow * lightEnergy, lightResult);
    }

    for (TileLightIterator k = GetTilePointLights(tile); AdvanceTileLight(k);)
    {
        uint i = k.lightIndex;
        PointLightData pointLight = GetPointLight(int(i));
        vec3 lightDirection = pointLight.position.xyz - brdfData.positionWS;
        float distance = length(lightDirection);
        if (distance >= pointLight.radius || distance < 1e-5) continue;
        pointLight.color.rgb *= SampleSurfaceLightCookie(1 + int(i), brdfData.positionWS);

        lightDirection /= distance;
        float attenuation = 1.0 - (distance / pointLight.radius);
        attenuation *= attenuation;

        float pShadow = SamplePointShadowMapBRDF(brdfData.positionWS, brdfData.normal, lightDirection, punctualShadowMap, int(i));
        if (IsPointShadowFallbackSelected(tile, i))
        {
            pShadow = BlendPunctualShadowFallback(
                pShadow,
                SamplePunctualScreenSpaceShadow(brdfData.positionWS, brdfData.normal, lightDirection, distance),
                0u, int(i));
        }

        vec3 lightEnergy = pointLight.color.rgb * pointLight.intensity;
        AddVegetationLight(brdfData, veg, lightDirection, pShadow * attenuation * lightEnergy, lightResult);
    }

    for (TileLightIterator k = GetTileSpotLights(tile); AdvanceTileLight(k);)
    {
        uint i = k.lightIndex;
        SpotLightData spotLight = GetSpotLight(int(i));
        vec3 lightDirection = spotLight.position.xyz - brdfData.positionWS;
        float distance = length(lightDirection);
        if (distance >= spotLight.radius || distance < 1e-5) continue;

        lightDirection /= distance;
        float attenuation = 1.0 - (distance / spotLight.radius);
        attenuation *= attenuation;

        float coneAngle = dot(normalize(spotLight.direction.xyz), normalize(lightDirection));
        if (coneAngle < cos(spotLight.outerConeAngle)) continue;
        spotLight.color.rgb *= SampleSurfaceLightCookie(LIGHT_COOKIE_SPOT_OFFSET + int(i), brdfData.positionWS);

        float innerConeAngle = cos(spotLight.innerConeAngle);
        float outerConeAngle = cos(spotLight.outerConeAngle);
        float coneAttenuation = clamp((coneAngle - outerConeAngle) / (innerConeAngle - outerConeAngle), 0.0, 1.0);

        float sShadow = SampleSpotShadowMapBRDF(brdfData.positionWS, brdfData.normal, lightDirection, punctualShadowMap, int(i));
        if (IsSpotShadowFallbackSelected(tile, i))
        {
            sShadow = BlendPunctualShadowFallback(
                sShadow,
                SamplePunctualScreenSpaceShadow(brdfData.positionWS, brdfData.normal, lightDirection, distance),
                1u, int(i));
        }

        float falloff = attenuation * coneAttenuation;
        vec3 lightEnergy = spotLight.color.rgb * spotLight.intensity;
        AddVegetationLight(brdfData, veg, lightDirection, sShadow * falloff * lightEnergy, lightResult);
    }
}

#endif // BRDF_VEGETATION_INCLUDED
