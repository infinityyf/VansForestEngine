#version 450
#extension GL_GOOGLE_include_directive : require
#include "../../../EngineAssets/Shaders/Transparency/TransparencyFragment.glsl"
layout(early_fragment_tests) in;
layout(push_constant) uniform Params
{
    VansTransparencyCaptureParamsGPU frame;
    vec4 material;
    float deviceDepth;
    uint stableToken;
    uint kindAndFlags;
    float blendCoefficient;
} params;
void main()
{
    uvec2 pixel = uvec2(gl_FragCoord.xy);
    if (params.material.a <= 0.0 || (pixel.x + pixel.y + params.stableToken) % 5u == 0u) discard;
    bool hair=(params.kindAndFlags & VANS_TRANSPARENCY_KIND_MASK)==VANS_TRANSPARENCY_KIND_HAIR;
    TransparencyRecordFragment(gl_FragCoord.z, params.stableToken, hair ? params.kindAndFlags : VANS_TRANSPARENCY_KIND_SURFACE | params.kindAndFlags,
        hair ? floatBitsToUint(params.blendCoefficient) : params.stableToken,
        TransparencyTransport(params.material.rgb * params.material.a, vec3(hair ? exp(-params.blendCoefficient) : 1.0-params.material.a*params.blendCoefficient)),
        hair ? 1.0-exp(-params.blendCoefficient) : params.material.a,
        hair ? 1.0-exp(-params.blendCoefficient) : params.material.a*params.blendCoefficient,
        vec2(0.0), params.deviceDepth * 10.0, 0u);
}
