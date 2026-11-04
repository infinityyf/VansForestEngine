#version 450
#extension GL_GOOGLE_include_directive : require
#include "../../../EngineAssets/Shaders/Transparency/TransparencyMotion.glsl"
layout(std430,set=1,binding=5) writeonly buffer MotionProbe { vec4 probe[]; };
void main()
{
    uvec2 pixel=uvec2(gl_FragCoord.xy);uint policy=TransparencyGeometryMotionPolicy();
    probe[pixel.y*32u+pixel.x]=vec4(TransparencyGeometryMotion(),float(policy&VANS_TRANSPARENCY_MOTION_VALID),float(policy&VANS_TRANSPARENCY_MOTION_UNSTABLE));
}
