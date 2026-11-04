#version 450
#extension GL_GOOGLE_include_directive : require
#include "../../Common/CameraData.glsl"
#include "../../Common/VansDrawSubmission.glsl"
#include "../../Transparency/TransparencyFragment.glsl"
#include "../../Transparency/TransparencyMotion.glsl"
#include "SimpleColorSurface.glsl"
layout(early_fragment_tests) in;
layout(location=0) in vec2 frag_uv;
layout(location=1) in vec3 normal_ws;
layout(location=2) in vec3 position_world;
void main()
{
    vec4 surface = EvaluateSimpleColorSurface(frag_uv, normal_ws, position_world);
    uint token = uint(VansGetDrawData().passUser0) + uint(gl_PrimitiveID);
    TransparencyRecordFragment(gl_FragCoord.z, token, VANS_TRANSPARENCY_KIND_SURFACE, 0u,
        TransparencyTransport(surface.rgb * surface.a, vec3(1.0-surface.a)),
        surface.a, surface.a, TransparencyGeometryMotion(), length(position_world-cameraPosition.xyz), TransparencyGeometryMotionPolicy());
}
