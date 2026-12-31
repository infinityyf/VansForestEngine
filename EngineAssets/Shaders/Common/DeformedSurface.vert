#version 450
#extension GL_GOOGLE_include_directive : require

#include "CameraData.glsl"
#include "ModelData.glsl"
#include "VansDrawSubmission.glsl"
#include "VertexDeformation.glsl"

layout( location = 0 ) in vec4 position;
layout( location = 1 ) in vec2 uv;
layout( location = 2 ) in vec3 normal;
layout( location = 3 ) in vec4 tangentFrame;

layout( location = 0 ) out vec2 frag_uv;
layout( location = 1 ) out vec3 normal_ws;
layout( location = 2 ) out vec3 tangent_ws;
layout( location = 3 ) out vec3 bitangent_ws;
layout( location = 4 ) out vec3 position_world;
layout( location = 5 ) out vec4 motion_current_clip;
layout( location = 6 ) out vec4 motion_previous_clip;
layout(location = 13) flat out float modelOrientation;
layout(location = 14) flat out float decalReceiverGroup;

void main()
{
    VansDrawData drawData = VansGetDrawData();
    int objectIndex = drawData.transformIndex;
    decalReceiverGroup = ModelBuffer.transforms[objectIndex].Position.w;
    mat4 ModelMatrix  = ModelBuffer.transforms[objectIndex].ModelMatrix;
    mat4 PreviousModelMatrix = ModelBuffer.transforms[objectIndex].PrevModelMatrix;
    mat4 NormalMatrix = ModelBuffer.transforms[objectIndex].NormalMatrix;

    VansVertexSurface surface;
    surface.position = position;
    surface.normal = normal;
    surface.tangent = tangentFrame.xyz;
    surface.bitangent = VansBuildBitangent(normal, tangentFrame.xyz, tangentFrame.w);
    VansApplyVertexDeformation(surface, drawData.vertexFeatureMask);

    vec4 worldPosition = ModelMatrix * surface.position;
    gl_Position = VPMatrix * worldPosition;
    motion_current_clip = UnjitteredVPMatrix * worldPosition;
    motion_previous_clip = (drawData.vertexFeatureMask & 0x80000000u) != 0u ? motion_current_clip :
        LastUnjitteredVPMatrix * VansGetPreviousWorldPosition(position, drawData.vertexFeatureMask, PreviousModelMatrix);
    // 镜像会翻转图元绕序。逆转置只用于法线，UV 轴跟随模型的线性变换。
    mat3 linear = mat3(ModelMatrix);
    modelOrientation = determinant(linear) < 0.0 ? -1.0 : 1.0;
    vec3 n = mat3(NormalMatrix) * surface.normal;
    float len2 = dot(n, n);
    normal_ws = len2 > 1e-16 ? n * inversesqrt(len2) : vec3(0.0, 0.0, 1.0);
    tangent_ws = linear * surface.tangent;
    bitangent_ws = linear * surface.bitangent;

    frag_uv        = uv;
    position_world = worldPosition.xyz;
}
