#version 450
#extension GL_GOOGLE_include_directive : require
#include "../../../EngineAssets/Shaders/Transparency/TransparencyRecordLayout.h"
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
    const vec2 positions[3] = vec2[](vec2(-1,-1), vec2(3,-1), vec2(-1,3));
    gl_Position = vec4(positions[gl_VertexIndex], params.deviceDepth, 1.0);
}
