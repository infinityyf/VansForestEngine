#version 450
layout(location=0) in vec4 vertexColor;
layout(location=0) out vec4 outputColor;
layout(set=1,binding=2) uniform sampler2D footAlbedo;
layout(set=1,binding=3) uniform sampler2D footNormal;
layout(set=1,binding=4) uniform sampler2D footHeight;
layout(set=1,binding=5) uniform sampler2D tireAlbedo;
layout(set=1,binding=6) uniform sampler2D tireNormal;
layout(set=1,binding=7) uniform sampler2D tireHeight;
layout(location=1) out vec4 normal;
layout(location=2) out vec4 height;
void main()
{
    outputColor=vertexColor * texture(footAlbedo,vec2(.5)) * texture(tireAlbedo,vec2(.5));
    normal=texture(footNormal,vec2(.5)) * texture(tireNormal,vec2(.5));
    height=texture(footHeight,vec2(.5)) * texture(tireHeight,vec2(.5));
}
