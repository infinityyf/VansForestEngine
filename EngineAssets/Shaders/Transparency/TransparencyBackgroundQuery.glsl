#ifndef VANS_TRANSPARENCY_BACKGROUND_QUERY_GLSL
#define VANS_TRANSPARENCY_BACKGROUND_QUERY_GLSL
#include "TransparencyQueryPayload.glsl"
#include "../Common/SceneBackgroundQuery.glsl"
layout(set=1,binding=14) uniform sampler2D sceneBackgroundColor;
vec3 TransparencyQueryBackground(TransparencyRadianceQueryPayload payload,TransparencyTransport prefix)
{
    return SceneBackgroundQueryRadiance(sceneBackgroundColor,payload.policy.xy,payload.fallbackAndLod.w,
        payload.fallbackAndLod.rgb,prefix.radiance,prefix.transmittance,payload.policy.z<1.5 && payload.policy.w>0.0);
}

#endif
