#version 450
#extension GL_GOOGLE_include_directive : require
#include "ReflectionProbeTreeVertex.glsl"

layout(location = 0) in vec4 position;
layout(location = 1) in vec2 uv;
layout(location = 2) in vec3 normal;
layout(location = 3) in vec4 tangentFrame;

layout(location = 0) out vec2 surfaceUV;
layout(location = 1) out vec3 worldPosition;
layout(location = 2) out vec3 worldNormal;
layout(location = 3) out vec3 worldTangent;
layout(location = 4) out vec3 worldBitangent;

void main()
{
    mat4 model = instances[gl_InstanceIndex].modelMatrix;
    mat3 normalMatrix = transpose(inverse(mat3(model)));
    vec3 n = normalMatrix * normal;
    vec3 t = mat3(model) * tangentFrame.xyz;
    vec3 b = normalMatrix * cross(normal, tangentFrame.xyz) * (tangentFrame.w < 0.0 ? -1.0 : 1.0);
    worldNormal = dot(n, n) > 1e-8 ? normalize(n) : vec3(0.0, 1.0, 0.0);
    worldTangent = dot(t, t) > 1e-8 ? normalize(t) : vec3(1.0, 0.0, 0.0);
    worldBitangent = dot(b, b) > 1e-8 ? normalize(b) : normalize(cross(worldNormal, worldTangent));
    surfaceUV = uv;
    vec4 world = model * vec4(position.xyz, 1.0);
    worldPosition = world.xyz;
    gl_Position = captureCamera.viewProjection * world;
}
