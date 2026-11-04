#version 450
#extension GL_GOOGLE_include_directive : require
#define VANS_RIBBON_SOFT_DEPTH 0
#include "ParticleRibbonSurface.glsl"
#include "../Particle/ParticleTransparency.glsl"
layout(early_fragment_tests) in;
void main()
{
    vec4 color = EvaluateParticleRibbonSurface();
    CaptureParticleSurface(color, VANS_TRANSPARENCY_FLAG_ARTISTIC_BLEND, color.a);
}
