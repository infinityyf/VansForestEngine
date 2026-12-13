#version 450
#extension GL_GOOGLE_include_directive : require
#include "../../Transparency/TransparencyFrame.glsl"
#include "../../Transparency/TransparencyMetadata.glsl"
layout(push_constant) uniform HairCompositeParams { uint overflowOnly; };
layout(set=1,binding=0) uniform sampler2D hairColor;
layout(r32f,set=1,binding=1) uniform readonly image2D hairOpticalDepth;
layout(location=0) out vec4 outColor;
void main()
{
    ivec2 pixel=ivec2(gl_FragCoord.xy);
    if (overflowOnly != 0u && TransparencyTilePage(uvec2(pixel),transparencyFrame.tileColumns) != VANS_TRANSPARENCY_OVERFLOW_PAGE)
        discard;
    vec4 accumulation=texelFetch(hairColor,pixel,0);
    if(accumulation.a<=0.0001) discard;
    float opacity=1.0-exp(-imageLoad(hairOpticalDepth,pixel).r);
    outColor=vec4(accumulation.rgb/accumulation.a*opacity,opacity);
}
