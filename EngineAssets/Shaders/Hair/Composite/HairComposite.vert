#version 450
#extension GL_GOOGLE_include_directive : require
#include "../../Transparency/TransparencyFrame.glsl"
#include "../../Transparency/TransparencyMetadata.glsl"
layout(push_constant) uniform HairCompositeParams { uint overflowOnly; };
void main()
{
    vec2 corner = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    gl_Position = vec4(corner * 2.0 - 1.0, 0.0, 1.0);
    if (overflowOnly != 0u &&
        transparencyMetadata[transparencyFrame.metadataStatsOffset + VANS_TRANSPARENCY_STAT_OVERFLOW_PAGES] == 0u)
        gl_Position.z = 2.0;
}
