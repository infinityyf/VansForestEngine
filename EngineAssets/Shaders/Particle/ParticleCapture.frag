#version 450
#extension GL_GOOGLE_include_directive : require
#include "ParticleSurface.glsl"
#include "../Particle/ParticleTransparency.glsl"
layout(early_fragment_tests) in;
void main()
{
    vec4 color = EvaluateParticleSurface();
    CaptureParticleSurface(color, VANS_TRANSPARENCY_FLAG_ARTISTIC_BLEND, color.a);
}
