#version 450
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_GOOGLE_include_directive : require
#include "../../Common/CameraData.glsl"
#include "../../Common/TangentNormal.glsl"
// @ForestSurface
#define FOREST_GRASS_SURFACE
#include "GrassDeferredFragment.glsl"
