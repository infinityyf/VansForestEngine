#version 450
#extension GL_GOOGLE_include_directive : require
#define VANS_CARD_SOFT_DEPTH 0
#include "ParticleCardSurface.glsl"
#include "../Particle/ParticleTransparency.glsl"
layout(early_fragment_tests) in;
void main()
{
    vec4 color = EvaluateParticleCardSurface();
    float blendAlpha = color.a;
    uint flags = VANS_TRANSPARENCY_FLAG_ARTISTIC_BLEND;
    if (card.material.y > 0.5)
    {
        blendAlpha *= card.material.y > 2.5 ? -1.0 : card.material.y > 1.5 ? 0.5 : 0.0;
        flags |= VANS_TRANSPARENCY_FLAG_ATTENUATION_ONLY;
    }
    CaptureParticleSurface(color, flags, blendAlpha);
}
