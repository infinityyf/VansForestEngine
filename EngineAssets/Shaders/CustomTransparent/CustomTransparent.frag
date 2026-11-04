#version 450
#extension GL_GOOGLE_include_directive : require
#include "../Common/CameraData.glsl"
#include "../Common/VansDrawSubmission.glsl"
#include "../Atmosphere/AtmosphereCommon.glsl"
#include "../Atmosphere/AtmosphereMediaComposition.glsl"
#include "CustomTransparentSurface.glsl"
layout(location=4) in vec3 position_world;
layout(location=0) out vec4 outColor;
void main()
{
    vec4 surface = EvaluateCustomTransparentSurface();
    vec2 screenUv = gl_FragCoord.xy / max(ScreenParams.xy, vec2(1.0));
    vec3 radiance = CompositeAtmosphereSurfaceRadiance(screenUv, position_world, surface.rgb);
    outColor = vec4(surface.a * radiance, surface.a);
}
