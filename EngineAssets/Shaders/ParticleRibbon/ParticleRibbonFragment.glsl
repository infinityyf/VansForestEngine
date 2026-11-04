#include "ParticleRibbonSurface.glsl"
layout(location=0) out vec4 outColor;
void main()
{
    vec4 color = EvaluateParticleRibbonSurface();
    vec2 screenUV = gl_FragCoord.xy/max(ScreenParams.xy,vec2(1));
    color.rgb = CompositeAtmosphereSurfaceRadiance(screenUV,fragWorldPos,color.rgb);
    outColor = color;
}
