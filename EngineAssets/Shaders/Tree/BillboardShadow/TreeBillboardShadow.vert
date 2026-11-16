#version 450
#extension GL_GOOGLE_include_directive : require

#include "../../Lights/LightsData.glsl"
#include "../TreeInstance.glsl"
#include "../TreeShadowBillboard.glsl"

layout(std430,set=3,binding=0) readonly buffer TreeInstances { TreeInstanceGPU instances[]; };
layout(std430,set=3,binding=1) readonly buffer TreeVisibleIndices { uint visibleIndices[]; };
layout(push_constant) uniform TreeBillboardShadowPC { vec4 anchorRadius; vec4 atlasLayout; ivec4 draw; } pc;

layout(location=0) in vec4 position;
layout(location=1) in vec2 uv;
layout(location=0) out vec2 tileUV;
layout(location=1) flat out uint tileIndex;

void main()
{
    uint treeIndex = visibleIndices[uint(pc.draw.y) + gl_InstanceIndex];
    vec3 world = TreeShadowBillboardPosition(instances[treeIndex].modelMatrix,
        uDirectionLight.direction.xyz, pc.anchorRadius.xyz, position.xy, tileIndex);
    vec4 clip = uDirectionLight.shadowMatrix[pc.draw.z] * vec4(world, 1);
    clip.z = clip.z * 0.5 + 0.5;
    gl_Position = clip;
    tileUV = uv;
}
