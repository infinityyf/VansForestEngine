#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require

#include "../Common/TangentNormal.glsl"
#include "../Common/CameraData.glsl"
#include "../Common/VansDrawSubmission.glsl"
#include "../Common/MotionVector.glsl"
#include "../Common/RefractionMask.glsl"
#include "../BRDF/BRDFData.glsl"
#include "../Weather/SurfaceWeather.glsl"

layout(location = 0) in vec2 frag_uv;
#include "../Common/DeferredSurfaceFrame.glsl"
layout(location = 4) in vec3 position_world;
layout(location = 5) in vec4 motion_current_clip;
layout(location = 6) in vec4 motion_previous_clip;
layout(location = 14) flat in float decalReceiverGroup;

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
    VansDrawData drawData = VansGetDrawData();
    int materialIndex = drawData.materialIndex;
    ForestSelect(materialIndex);
    if (Coverage(CoverageInput(frag_uv)) < 0.0) discard;
    SurfaceData s = ForestDefaults();
    Surface(SurfaceInput(frag_uv, position_world), s);
    mat3 tbn = VansDeferredFrame();
    vec3 normal = VansDeferredNormal(tbn, s.normalTS);
    normal *= gl_FrontFacing ? modelOrientation : -modelOrientation;
    float puddleAmount = -1.0;
    uint effects = uint(max(drawData.passUser0, 0));
    if (!ForestAlphaTest() && effects != 0u)
    {
        puddleAmount = 0.0;
        SurfaceWeatherApplyGround(s.baseColor, s.roughness, normal, tbn[2],
            tbn, position_world.xz, effects, puddleAmount);
    }
    outNormal = vec4(normal, EncodeRefractionMask(drawData.passUser0, puddleAmount));
    outGBuffer0 = vec4(s.baseColor, s.roughness);
    outGBuffer1 = vec4(s.metallic, s.ao, VansEncodePbrSpecularId(s.specular), -decalReceiverGroup);
    if (ForestAlphaTest() && VansHasSubsurfaceTexture(materialDataBuffer.materials[materialIndex].albedo.w))
    {
        outNormal.w = 1.0;
        outGBuffer1 = vec4(frag_uv, VansEncodeStaticLeafId(materialIndex), float(materialIndex % 2048));
    }

    float linearDepth = (ViewMatrix * vec4(position_world, 1.0)).z;
    outGBuffer2 = vec4(position_world, -linearDepth);
    outMotionVector = VansMotionVectorFromClip(motion_current_clip, motion_previous_clip);
}
