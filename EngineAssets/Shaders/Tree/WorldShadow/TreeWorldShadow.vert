#version 450
#extension GL_GOOGLE_include_directive : require
#include "../TreeShadowBillboard.glsl"
#include "../TreeInstance.glsl"
layout(std140,set=1,binding=0) uniform WorldShadowView {
    mat4 viewProjection;vec4 lightDirection;vec4 sampling;uvec4 state;
} worldShadow;
layout(std430,set=3,binding=0) readonly buffer TreeInstances { TreeInstanceGPU instances[]; };
layout(push_constant) uniform TreeWorldShadowPC {vec4 anchorRadius;vec4 atlasLayout;ivec4 draw;} pc;
layout(location=0) in vec4 position;
layout(location=1) in vec2 uv;
layout(location=0) out vec2 tileUV;
layout(location=1) flat out uint tileIndex;
void main() {
    vec3 world = TreeShadowBillboardPosition(instances[gl_InstanceIndex].modelMatrix,
        worldShadow.lightDirection.xyz, pc.anchorRadius.xyz, position.xy, tileIndex);
    gl_Position=worldShadow.viewProjection*vec4(world,1);tileUV=uv;
}
