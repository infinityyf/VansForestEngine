#version 450
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_GOOGLE_include_directive : require
#define HAIR_CAPTURE_LOCAL_RADIANCE 1
#define HAIR_HAS_GI_PROBES 1
#include "HairCaptureMain.glsl"
