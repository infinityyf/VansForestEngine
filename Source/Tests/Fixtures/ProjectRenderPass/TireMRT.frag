#version 450
layout(location=0) in vec4 vertexColor;
layout(set=1,binding=2) uniform sampler2D albedoMap;
layout(set=1,binding=3) uniform sampler2D normalMap;
layout(set=1,binding=4) uniform sampler2D depthMap;
layout(location=0) out vec4 albedo;
layout(location=1) out vec4 normal;
layout(location=2) out vec4 deformation;
void main()
{
    albedo=vec4(texture(albedoMap,vec2(.5)).rgb,.5);
    normal=vec4(texture(normalMap,vec2(.5)).rgb,.5);
    deformation=vec4(vertexColor.r*texture(depthMap,vec2(.5)).r,.006,.75,1);
}
