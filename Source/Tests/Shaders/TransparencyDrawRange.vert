#version 450
#extension GL_GOOGLE_include_directive : require
#include "../../../EngineAssets/Shaders/Transparency/TransparencyRecordLayout.h"
layout(set=0,binding=VANS_TRANSPARENCY_BINDING_RECORDS,std430) readonly buffer Source { vec4 positions[]; } source;
layout(location=0) flat out uint firstToken;
void main()
{
    gl_Position=source.positions[gl_VertexIndex];
    firstToken=uint(gl_InstanceIndex);
}
