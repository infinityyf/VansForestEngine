#version 450
#extension GL_GOOGLE_include_directive : require

#define LightCBBind 0
#include "../Lights/LightsData.glsl"
#include "CrowdSkinning.glsl"

layout(location = 0) in vec4 position;
layout(location = 1) in vec3 normal;
layout(location = 0) out float shadowDepth;

void main()
{
    uint agent = visible.indices[gl_InstanceIndex];
    vec4 clip = uDirectionLight.shadowMatrix[draw.cascade] *
        instances[agent].model * skinMatrix(agent).current * position;
    clip.z = clip.z * 0.5 + 0.5;
    gl_Position = clip;
    shadowDepth = clip.z;
}
