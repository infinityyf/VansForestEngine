#version 450

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec2 inUV;
layout(location = 0) out vec2 fragUV;

layout(std140, set = 1, binding = 0) uniform BakeShadowView
{
    mat4 viewProjection;
} bakeShadowView;

layout(push_constant) uniform BakeShadowDraw
{
    mat4 model;
    ivec4 material;
} bakeShadowDraw;

void main()
{
    fragUV = inUV;
    gl_Position = bakeShadowView.viewProjection * bakeShadowDraw.model * vec4(inPosition, 1.0);
}
