#ifndef VANS_PCG_ROAD_DECAL_WEATHER_GLSL
#define VANS_PCG_ROAD_DECAL_WEATHER_GLSL

#include "PcgDecalSurface.glsl"
#include "../Weather/SurfaceWeather.glsl"

VansPcgDecalModifier VansShadePcgRoadDecal(VansPcgRoadDecalInputs sampled, vec3 geometricNormal,
    vec2 worldXZ, vec3 response)
{
    mat3 tangentFrame = VansPcgDecalTangentFrame(geometricNormal, sampled.directionU, sampled.directionV);
    vec3 normalWS = DecalSafeNormal(tangentFrame * sampled.tangentNormal, geometricNormal);
    float puddleAmount = 0.0;
    SurfaceWeatherApplyGround(sampled.albedo, sampled.roughness, normalWS, geometricNormal,
        tangentFrame, worldXZ, SurfaceWeatherWetFilmBit | SurfaceWeatherPuddleBit | SurfaceWeatherRippleBit,
        puddleAmount);

    return VansPcgRoadDecalModifier(sampled, normalWS, response);
}

#endif
