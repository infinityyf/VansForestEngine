#ifndef VANS_PUNCTUAL_SHADOW_VIEW_GLSL
#define VANS_PUNCTUAL_SHADOW_VIEW_GLSL
// Shared std430 declaration; CPU owner: VansPunctualShadowViewGPU (144 bytes).
struct PunctualShadowViewData
{
    mat4 worldToShadow;
    vec4 atlasScaleBias;
    vec4 atlasClamp;
    vec4 texelBiasParams;
    vec4 rectSourceAxes;
    vec2 depthToInverseZ;
    vec2 rectSourceDepth;
};
#endif
