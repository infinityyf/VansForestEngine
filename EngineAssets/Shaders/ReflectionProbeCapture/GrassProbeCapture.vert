#version 450
#extension GL_GOOGLE_include_directive : require
#include "ReflectionProbeCaptureCamera.glsl"
#include "ReflectionProbeGrassDraw.glsl"
#include "../Grass/GrassSurfaceNormal.glsl"

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec2 inUV;
layout(location = 2) in vec3 inNormal;
layout(location = 0) out vec2 surfaceUV;
layout(location = 1) out vec3 surfaceNormal;
layout(location = 2) out vec3 worldPosition;

struct CaptureGrassInstance { mat4 model; uvec4 offsets; };
layout(std430, set = 2, binding = 0) readonly buffer GrassInstances { CaptureGrassInstance instances[]; };
layout(std430, set = 2, binding = 1) readonly buffer GrassPoses { mat4 poses[]; };
layout(std430, set = 2, binding = 2) readonly buffer GrassScatter { vec4 scatterOffsets[]; };

void main()
{
    uint blades = grassDraw.geometry.y;
    CaptureGrassInstance instance = instances[uint(gl_InstanceIndex) / blades];
    uint subBlade = uint(gl_InstanceIndex) % blades;
    mat3 basis = mat3(instance.model);
    uint segments = grassDraw.geometry.x - 1u;
    float height = clamp((inPosition.y - grassDraw.skinAndMaterial.x) * grassDraw.skinAndMaterial.y, 0.0, 1.0);
    float bone = height * float(segments);
    uint first = min(uint(floor(bone)), segments - 1u);
    float weight = bone - float(first);
    mat4 skin = poses[instance.offsets.x + first] * (1.0 - weight) + poses[instance.offsets.x + first + 1u] * weight;
    vec3 normal = inNormal;
    if (grassDraw.geometry.z != 0u)
    {
        float side = (inUV.x * 2.0 - 1.0) * 0.6;
        normal = vec3(side, 0.0, sqrt(1.0 - side * side));
    }
    surfaceNormal = GrassTransformNormal(mat3(skin) * basis, normal);
    surfaceUV = inUV;
    worldPosition = instance.model[3].xyz + basis * scatterOffsets[instance.offsets.y + subBlade].xyz +
        (skin * vec4(basis * inPosition, 1.0)).xyz;
    gl_Position = captureCamera.viewProjection * vec4(worldPosition, 1.0);
}
