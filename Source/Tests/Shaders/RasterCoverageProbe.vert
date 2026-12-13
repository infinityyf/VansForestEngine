#version 460
#extension GL_GOOGLE_include_directive : require
#include "../../../EngineAssets/Shaders/Common/SkeletalSkinning.glsl"
layout(push_constant) uniform Transform { mat4 model; mat4 viewProjection; } frame;
layout(set=0,binding=1,std430) readonly buffer Input { vec4 corners[]; } source;
layout(location=0) flat out uint caseIndex;
const uint indices[36]=uint[](0,1,3,0,3,2,4,6,7,4,7,5,0,4,5,0,5,1,
    2,3,7,2,7,6,0,2,6,0,6,4,1,5,7,1,7,3);
void main()
{
    caseIndex=gl_InstanceIndex;
    vec4 p=source.corners[caseIndex*8u+indices[gl_VertexIndex]];
    if((uint(p.w)&1u)!=0u) p.xyz=vec3(unpackHalf2x16(packHalf2x16(p.xy)),unpackHalf2x16(packHalf2x16(p.zz)).x);
    vec4 position=vec4(p.xyz,1.0);
    if((uint(p.w)&2u)!=0u) position=((uint(p.w)&4u)!=0u ? VansBuildPreviousSkinMatrix() : VansBuildCurrentSkinMatrix())*position;
    gl_Position=frame.viewProjection*(frame.model*position);
}
