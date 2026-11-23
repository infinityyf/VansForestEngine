#version 450
layout(set=0,binding=43) uniform sampler2D projectRenderTextures[16];
layout(location=0) out vec4 color;
void main()
{
    color=texture(projectRenderTextures[0],gl_FragCoord.xy/vec2(32));
}
