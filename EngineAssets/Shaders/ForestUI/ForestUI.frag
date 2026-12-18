#version 450
layout(set=0,binding=0) uniform sampler2D page;
layout(location=0) in vec2 atlas;
layout(location=1) in vec4 tint;
layout(location=0) out vec4 result;

void main()
{
    vec4 sampleValue = texture(page, abs(atlas));
    vec4 rgba = tint * (atlas.x < 0.0 ? vec4(1.0,1.0,1.0,sampleValue.r) : sampleValue);
    result = vec4(rgba.rgb * rgba.a, rgba.a);
}
