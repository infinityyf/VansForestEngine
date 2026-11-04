#version 450
#extension GL_GOOGLE_include_directive : require
#include "ParticleSurface.glsl"
layout(location=0) out vec4 outColor;
void main()
{
    vec4 color = EvaluateParticleSurface();
    vec2 screenUv = gl_FragCoord.xy / max(ScreenParams.xy, vec2(1.0));
    color.rgb = CompositeAtmosphereSurfaceRadiance(screenUv, fragWorldPos, color.rgb);
    outColor = color;
}
