#version 450
#extension GL_GOOGLE_include_directive : require

#include "../Common/CameraData.glsl"
#include "CrowdSkinning.glsl"

layout(location = 0) in vec4 position;
layout(location = 1) in vec2 uv;
layout(location = 2) in vec3 normal;
layout(location = 3) in vec4 tangentFrame;

layout(location = 0) out vec2 frag_uv;
layout(location = 1) out vec3 normal_ws;
layout(location = 2) out vec3 tangent_ws;
layout(location = 3) out vec3 bitangent_ws;
layout(location = 4) out vec3 position_world;
layout(location = 5) out vec4 motion_current_clip;
layout(location = 6) out vec4 motion_previous_clip;
layout(location = 14) flat out float decalReceiverGroup;
layout(location = 15) flat out uvec4 vansDrawDataPayload;

layout(std430, set = 1, binding = 6) readonly buffer CrowdMaterials
{
    uint indices[];
} materials;

void main()
{
    uint agent = visible.indices[gl_InstanceIndex];
    CrowdInstance instance = instances[agent];
    CrowdBone pose = skinMatrix(agent);
    mat4 posedModel = instance.model * pose.current;
    vec4 worldPosition = posedModel * position;
    gl_Position = VPMatrix * worldPosition;
    motion_current_clip = UnjitteredVPMatrix * worldPosition;
    motion_previous_clip = LastUnjitteredVPMatrix * instance.previousModel * pose.previous * position;
    mat3 basis = mat3(posedModel);
    normal_ws = normalize(basis * normal);
    tangent_ws = normalize(basis * tangentFrame.xyz);
    bitangent_ws = normalize(basis * (cross(normal, tangentFrame.xyz) * sign(tangentFrame.w)));
    frag_uv = uv;
    position_world = worldPosition.xyz;
    decalReceiverGroup = 0.0;
    vansDrawDataPayload = uvec4(agent, materials.indices[instance.appearance.x + draw.materialSlot], 0u, 0u);
}
