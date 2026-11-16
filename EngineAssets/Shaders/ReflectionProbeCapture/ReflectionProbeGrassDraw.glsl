#ifndef VANS_REFLECTION_PROBE_GRASS_DRAW_GLSL
#define VANS_REFLECTION_PROBE_GRASS_DRAW_GLSL

layout(push_constant) uniform CaptureGrassDraw
{
    uvec4 geometry;
    vec4 skinAndMaterial;
    vec4 lighting;
} grassDraw;

#endif
