#version 450
#extension GL_GOOGLE_include_directive : require
layout(early_fragment_tests) in;
#include "../Common/CameraData.glsl"
#include "../Common/VansDrawSubmission.glsl"
#include "../Common/MotionVector.glsl"
layout(location=1) in vec3 normal_ws;
layout(location=4) in vec3 position_world;
layout(location=5) in vec4 motion_current_clip;
layout(location=6) in vec4 motion_previous_clip;
layout(location=0) out vec4 outNormal;
layout(location=1) out vec4 outGBuffer0;
layout(location=2) out vec4 outGBuffer1;
layout(location=3) out vec4 outGBuffer2;
layout(location=4) out vec2 outMotionVector;
layout(location=5) out float outTreeLocalVisibility;
void main()
{
    // PT only, standard rigid opaque surfaces with no refraction, weather or decal flags.
    // Exact half integers. A negative material tag cannot be produced by ordinary metallic.
    uint instance=uint(VansGetDrawData().passUser0);
    uint triangle=uint(gl_PrimitiveID);
    outGBuffer1=vec4(-1024.0-float(instance>>11u),float(instance&2047u),float(triangle>>11u),float(triangle&2047u));
    outGBuffer2=vec4(position_world,-(ViewMatrix*vec4(position_world,1.0)).z);
    outMotionVector=VansMotionVectorFromClip(motion_current_clip,motion_previous_clip);
    outTreeLocalVisibility=1.0;
    outNormal=vec4(normalize(normal_ws),-1);
    outGBuffer0=vec4(0);
}
