#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require

#include "../Common/VansDrawSubmission.glsl"
#include "../Common/TangentNormal.glsl"
#define FOREST_SHADOW

layout(location = 0) in float shadowDepth;
layout(location = 1) in vec2 fragUV;

// @ForestSurface

layout(location = 0) out vec4 outPut;

void main()
{
    ForestSelect(VansGetDrawData().materialIndex);
    if (Coverage(CoverageInput(fragUV)) < 0.0) discard;
    outPut = vec4(shadowDepth);
}
