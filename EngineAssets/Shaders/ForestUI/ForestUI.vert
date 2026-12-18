#version 450
layout(push_constant) uniform Screen { vec2 pixelToClip; } screen;
layout(location=0) in vec2 position;
layout(location=1) in vec2 uv;
layout(location=2) in vec4 color;
layout(location=0) out vec2 atlas;
layout(location=1) out vec4 tint;

void main()
{
    gl_Position = vec4(position * screen.pixelToClip - vec2(1.0), 0.0, 1.0);
    atlas = uv;
    tint = color;
}
