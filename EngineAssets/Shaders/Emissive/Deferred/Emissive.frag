#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require

layout(early_fragment_tests) in;
#include "../../Common/TangentNormal.glsl"
#include "../../Common/CameraData.glsl"
#include "../../Common/VansDrawSubmission.glsl"
#include "../../Common/MotionVector.glsl"
#include "../../BRDF/BRDFData.glsl"

layout(location = 0) in vec2 frag_uv;
#include "../../Common/DeferredSurfaceFrame.glsl"
layout(location = 4) in vec3 position_world;
layout(location = 5) in vec4 motion_current_clip;
layout(location = 6) in vec4 motion_previous_clip;

// @ForestSurface
layout(location = 0) out vec4 outNormal;
layout(location = 1) out vec4 outGBuffer0;
layout(location = 2) out vec4 outGBuffer1;
layout(location = 3) out vec4 outGBuffer2;
layout(location = 4) out vec2 outMotionVector;

layout(location=5) out float outTreeLocalVisibility;
void main()
{
    outTreeLocalVisibility=1.0;
    ForestSelect(VansGetDrawData().materialIndex);
    SurfaceData s = ForestDefaults();
    Surface(SurfaceInput(frag_uv, position_world), s);
    mat3 tbn = VansDeferredFrame();
    vec3 normal = VansDeferredNormal(tbn, s.normalTS);
    normal *= gl_FrontFacing ? modelOrientation : -modelOrientation;
    float linearDepth = (ViewMatrix * vec4(position_world, 1.0)).z;
    outNormal = vec4(normal, -1.0);
    if (!ForestMixedEmission || max(max(s.emission.r, s.emission.g), s.emission.b) > (2.0 / 255.0))
    {
        outGBuffer0 = vec4(s.emission, max(0.0, s.emissionStrength));
        outGBuffer1 = vec4(0.0, 0.0, float(MATERIAL_ID_EMISSIVE), 0.0);
    }
    else
    {
        outGBuffer0 = vec4(s.baseColor, clamp(s.roughness, 0.045, 1.0));
        outGBuffer1 = vec4(clamp(s.metallic, 0.0, 1.0), clamp(s.ao, 0.0, 1.0),
            VansEncodePbrSpecularId(s.specular), 1.0);
    }
    outGBuffer2 = vec4(position_world, -linearDepth);
    outMotionVector = VansMotionVectorFromClip(motion_current_clip, motion_previous_clip);
}
