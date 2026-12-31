#version 450
#extension GL_GOOGLE_include_directive : require
#include "ParticleSixWaySurface.glsl"
#include "../Particle/ParticleTransparency.glsl"
layout(early_fragment_tests) in;
void main()
{
    // Keep implicit texture derivatives and mesh normals in uniform control flow.
    // Dense tiles already shaded during normal capture need no replay lighting.
    bool capture = transparencyFrame.mode == VANS_TRANSPARENCY_MODE_CAPTURE;
    bool replay = transparencyFrame.rank == VANS_TRANSPARENCY_EMPTY_KEY &&
        (capture || transparencyFrame.mode == VANS_TRANSPARENCY_MODE_MEASURE_RECORDS);
    bool required = !replay || TransparencyCompactAddress(uvec2(gl_FragCoord.xy)) != VANS_TRANSPARENCY_EMPTY_KEY;
    vec4 color = EvaluateParticleSixWaySurface(required && capture);
    if (!required) return;
    CaptureParticleSurface(color, VANS_TRANSPARENCY_FLAG_ARTISTIC_BLEND, color.a);
}
