#version 450
layout(location=0) in vec4 vertexColor;
layout(set=1,binding=2) uniform sampler2D footAlbedo;
layout(set=1,binding=3) uniform sampler2D footNormal;
layout(set=1,binding=4) uniform sampler2D footHeight;
layout(set=1,binding=5) uniform sampler2D tireAlbedo;
layout(set=1,binding=6) uniform sampler2D tireNormal;
layout(set=1,binding=7) uniform sampler2D tireHeight;
layout(location=0) out vec4 albedo;
layout(location=1) out vec4 normal;
layout(location=2) out vec4 deformation;
void main()
{
    albedo=vec4(mix(texture(footAlbedo,vec2(.5)),texture(tireAlbedo,vec2(.5)),.5).rgb,.5);
    normal=vec4(mix(texture(footNormal,vec2(.5)),texture(tireNormal,vec2(.5)),.5).rgb,.5);
    deformation=vec4(vertexColor.r*mix(texture(footHeight,vec2(.5)),texture(tireHeight,vec2(.5)),.5).r,.006,.75,1);
}
