#ifndef VANS_NEAR_MEDIA_LIGHTING_ENVIRONMENT_GLSL
#define VANS_NEAR_MEDIA_LIGHTING_ENVIRONMENT_GLSL

// 未绑定天体或派生月光未匹配天体时，天空补光仍来自未缩放的天体准备值。
vec3 NearMediaSkyFallbackIrradiance()
{
    if (uAtmosphereFrame.preparedMainLightDirectionAndValidity.w <= 0.5)
        return vec3(0.0);
    return max(uAtmosphereFrame.preparedMainLightColorAndIntensity.rgb, vec3(0.0)) *
        max(uAtmosphereFrame.preparedMainLightColorAndIntensity.w, 0.0) *
        ATM_INV_FOUR_PI;
}

#endif
