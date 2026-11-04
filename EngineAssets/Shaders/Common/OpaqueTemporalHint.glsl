#ifndef FOREST_OPAQUE_TEMPORAL_HINT_GLSL
#define FOREST_OPAQUE_TEMPORAL_HINT_GLSL
layout(set=3,binding=6,r32ui) uniform uimage2D opaqueTemporalHints;
void PublishOpaqueTemporalHint(float amount)
{
    if(amount>0.)imageAtomicMax(opaqueTemporalHints,ivec2(gl_FragCoord.xy),uint(round(clamp(amount,0.,1.)*65535.)));
}
#endif
