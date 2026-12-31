#version 450
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_GOOGLE_include_directive : require

#include "../../Common/CameraData.glsl"
#include "../../Atmosphere/AtmosphereCommon.glsl"
#include "../../Atmosphere/AtmosphereMediaComposition.glsl"

layout( location = 0 ) in vec2 frag_uv;
layout( location = 1 ) in vec3 normal_ws;
layout( location = 2 ) in vec3 position_world;

#include "SimpleColorSurface.glsl"

// Single color output with alpha
layout( location = 0 ) out vec4 outColor;

void main()
{
    vec4 surface = EvaluateSimpleColorSurface(frag_uv, normal_ws, position_world);
    vec2 screenUv = gl_FragCoord.xy / max(ScreenParams.xy, vec2(1.0));
    outColor = vec4(CompositeAtmosphereSurfaceRadiance(
        screenUv, position_world, surface.rgb), surface.a);
}
