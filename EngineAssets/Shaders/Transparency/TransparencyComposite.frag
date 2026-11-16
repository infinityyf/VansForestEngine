#version 450
#extension GL_GOOGLE_include_directive : require
#include "TransparencyFrame.glsl"
#include "TransparencyResolveState.glsl"
layout(push_constant) uniform TransparencyResolveConstants { VansTransparencyResolveParamsGPU resolveRegion; };
layout(location=0) out vec4 color;
void main()
{
    uvec2 pixel=uvec2(gl_FragCoord.xy);
    if(any(greaterThanEqual(pixel,uvec2(transparencyFrame.width,transparencyFrame.height)))) discard;
    uint dense=TransparencyDensePixel(pixel,transparencyFrame);
    if(dense==VANS_TRANSPARENCY_EMPTY_KEY) discard;
    uint pixels=transparencyFrame.frontKeyCapacity/VANS_TRANSPARENCY_FRONT_LAYER_COUNT;
    uint words=uint(transparencyMetadata.length());
    uint stateOffset=TransparencyResolveStateOffset(transparencyFrame,resolveRegion.resolveStateOffsetWords);
    if(stateOffset==0u || pixels>words/VANS_TRANSPARENCY_RESOLVE_STATE_WORDS ||
        stateOffset>words-pixels*VANS_TRANSPARENCY_RESOLVE_STATE_WORDS) discard;
    TransparencyResolveState state=TransparencyLoadResolveState(stateOffset+dense*VANS_TRANSPARENCY_RESOLVE_STATE_WORDS);
    if((state.flags & (TRANSPARENCY_RESOLVE_ACTIVE|TRANSPARENCY_RESOLVE_COMPLETE))!=(TRANSPARENCY_RESOLVE_ACTIVE|TRANSPARENCY_RESOLVE_COMPLETE)) discard;
    bool nativeAlpha=(state.flags&TRANSPARENCY_RESOLVE_GENERAL)==0u;
    if(nativeAlpha!=(resolveRegion.compositionMode==VANS_TRANSPARENCY_COMPOSITE_NATIVE_ALPHA)) discard;
    if(nativeAlpha) color=vec4(state.transport.radiance,1.0-state.alphaRetention);
    else
    {
        uint base=stateOffset+dense*VANS_TRANSPARENCY_RESOLVE_STATE_WORDS;
        color=TransparencyLoadResolvedColor(base);
    }
}
