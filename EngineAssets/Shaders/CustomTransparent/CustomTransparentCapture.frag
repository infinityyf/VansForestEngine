#version 450
#extension GL_GOOGLE_include_directive : require
#include "../Common/CameraData.glsl"
#include "../Common/VansDrawSubmission.glsl"
#include "../Transparency/TransparencyFragment.glsl"
#include "CustomTransparentSurface.glsl"
#include "../Transparency/TransparencyMotionMath.glsl"
layout(early_fragment_tests) in;
layout(location=4) in vec3 position_world;
// The shared deformed vertex already exports these exact opaque-motion inputs.
layout(location=5) in vec4 motion_current_clip;
layout(location=6) in vec4 motion_previous_clip;
void main()
{
    vec4 surface = EvaluateCustomTransparentSurface();
    uint token = uint(VansGetDrawData().passUser0) + uint(gl_PrimitiveID);
    TransparencyRecordFragment(gl_FragCoord.z, token, VANS_TRANSPARENCY_KIND_SURFACE, 0u,
        TransparencyTransport(surface.rgb * surface.a, vec3(1.0 - surface.a)),
        surface.a, surface.a, TransparencyMotionFromClips(motion_current_clip,motion_previous_clip,vec2(1.0,0.0)),
        length(position_world-cameraPosition.xyz),TransparencyMotionPolicyFromClips(motion_current_clip,motion_previous_clip,vec2(1.0,0.0)));
}
