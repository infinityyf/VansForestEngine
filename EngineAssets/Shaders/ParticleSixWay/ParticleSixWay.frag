#version 450
#extension GL_GOOGLE_include_directive : require
#include "ParticleSixWaySurface.glsl"
layout(location=0) out vec4 outColor;
void main()
{
    vec4 color = EvaluateParticleSixWaySurface(true);
    vec2 screenUv = gl_FragCoord.xy / max(ScreenParams.xy, vec2(1.0));
    outColor = vec4(CompositeAtmosphereSurfaceRadiance(screenUv, fragWorldPos, color.rgb), color.a);
}
