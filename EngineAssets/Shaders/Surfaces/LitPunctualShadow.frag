#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require

#include "../Common/VansDrawSubmission.glsl"
#include "../Common/TangentNormal.glsl"
#define FOREST_SHADOW

layout(location = 0) in vec2 fragUV;

// @ForestSurface

void main()
{
    ForestSelect(VansGetDrawData().materialIndex);
    if (Coverage(CoverageInput(fragUV)) < 0.0) discard;
}
