#version 450
#extension GL_GOOGLE_include_directive : require
#include "../TreeBillboardViews.glsl"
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
    mat4 model=instances[gl_InstanceIndex].modelMatrix;
    vec3 direction=normalize(worldShadow.lightDirection.xyz);
    vec3 localDirection=normalize(inverse(mat3(model))*direction);
    tileIndex=TreeBillboardSelectView(localDirection,TreeBillboardViewCount);
    mat3 capture=TreeBillboardBasis(TreeBillboardDirection(tileIndex));
    vec3 right=mat3(model)*capture[0],up=mat3(model)*capture[1];
    right-=direction*dot(right,direction);up-=direction*dot(up,direction);
    vec3 anchor=pc.anchorRadius.xyz,center=(model*vec4(anchor,1)).xyz;
    vec3 root=-mat3(model)*anchor;root-=direction*dot(root,direction);
    vec3 rootOnImage=right*dot(-anchor,capture[0])+up*dot(-anchor,capture[1]);
    vec3 world=center+right*position.x+up*position.y+root-rootOnImage;
    gl_Position=worldShadow.viewProjection*vec4(world,1);tileUV=uv;
}
