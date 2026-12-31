#version 450
#extension GL_GOOGLE_include_directive : require
#include "TransparencyFrame.glsl"
#include "TransparencyResolveState.glsl"
#include "TransparencyCompact.glsl"
layout(push_constant) uniform TransparencyResolveConstants { VansTransparencyResolveParamsGPU resolveRegion; };
layout(location=0) out vec4 color;
void main()
{
    uvec2 pixel=uvec2(gl_FragCoord.xy);
    if(any(greaterThanEqual(pixel,uvec2(transparencyFrame.width,transparencyFrame.height)))) discard;
    uint dense=transparencyFrame.rank==VANS_TRANSPARENCY_EMPTY_KEY ? VANS_TRANSPARENCY_EMPTY_KEY : TransparencyDensePixel(pixel,transparencyFrame);
    if(dense==VANS_TRANSPARENCY_EMPTY_KEY)
    {
        uint page = TransparencyTilePage(pixel,transparencyFrame.tileColumns);
        uint base = CompactPixel(page,pixel,transparencyFrame);
        if (base == VANS_TRANSPARENCY_EMPTY_KEY) discard;
        color = vec4(unpackHalf2x16(CompactRead(base)),unpackHalf2x16(CompactRead(base+1u)));
        return;
    }
    uint pixels=transparencyFrame.frontKeyCapacity/VANS_TRANSPARENCY_FRONT_LAYER_COUNT;
    uint words=uint(transparencyMetadata.length());
    uint stateOffset=TransparencyResolveStateOffset(transparencyFrame,resolveRegion.resolveStateOffsetWords);
    if(stateOffset==0u || pixels>words/VANS_TRANSPARENCY_RESOLVE_STATE_WORDS ||
        stateOffset>words-pixels*VANS_TRANSPARENCY_RESOLVE_STATE_WORDS) discard;
    uint base=stateOffset+dense*VANS_TRANSPARENCY_RESOLVE_STATE_WORDS;
    uint flags=transparencyMetadata[base+VANS_TRANSPARENCY_RESOLVE_FLAGS_WORD];
    const uint ready=TRANSPARENCY_RESOLVE_ACTIVE|TRANSPARENCY_RESOLVE_COMPLETE;
    if ((flags & ready)!=ready) discard;
    color=TransparencyLoadResolvedColor(base);
}
