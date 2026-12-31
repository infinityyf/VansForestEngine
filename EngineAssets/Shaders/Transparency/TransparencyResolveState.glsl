#ifndef VANS_TRANSPARENCY_RESOLVE_STATE_GLSL
#define VANS_TRANSPARENCY_RESOLVE_STATE_GLSL
#include "TransparencyCapture.glsl"
#include "TransparencyTemporalState.glsl"
const uint TRANSPARENCY_RESOLVE_ACTIVE=1u;
const uint TRANSPARENCY_RESOLVE_COMPLETE=2u;
struct TransparencyResolveState { float alphaRetention; uint flags; TransparencyTemporalState temporal; };
TransparencyResolveState TransparencyIdentityResolveState()
{ return TransparencyResolveState(1.0,0u,TransparencyIdentityTemporalState()); }
TransparencyResolveState TransparencyLoadResolveState(uint base)
{
    return TransparencyResolveState(
        uintBitsToFloat(transparencyMetadata[base+3u]),transparencyMetadata[base+VANS_TRANSPARENCY_RESOLVE_FLAGS_WORD],
        TransparencyUnpackTemporalState(uvec4(transparencyMetadata[base+6u],transparencyMetadata[base+7u],
            transparencyMetadata[base+8u],transparencyMetadata[base+9u]),
            uvec2(transparencyMetadata[base+10u],transparencyMetadata[base+11u])));
}
void TransparencyStoreResolveState(uint base,TransparencyResolveState state,vec4 resolvedColor)
{
    uvec4 c=floatBitsToUint(vec4(resolvedColor.rgb,state.alphaRetention));
    transparencyMetadata[base]=c.x;transparencyMetadata[base+1u]=c.y;
    transparencyMetadata[base+2u]=c.z;transparencyMetadata[base+3u]=c.w;
    transparencyMetadata[base+VANS_TRANSPARENCY_RESOLVE_FLAGS_WORD]=state.flags;
    transparencyMetadata[base+5u]=floatBitsToUint(resolvedColor.a);
    uvec4 geometry;uvec2 masks;
    TransparencyPackTemporalState(state.temporal,geometry,masks);
    transparencyMetadata[base+6u]=geometry.x;transparencyMetadata[base+7u]=geometry.y;
    transparencyMetadata[base+8u]=geometry.z;transparencyMetadata[base+9u]=geometry.w;
    transparencyMetadata[base+10u]=masks.x;transparencyMetadata[base+11u]=masks.y;
}
vec4 TransparencyLoadResolvedColor(uint base)
{
    return uintBitsToFloat(uvec4(transparencyMetadata[base],transparencyMetadata[base+1u],
        transparencyMetadata[base+2u],transparencyMetadata[base+5u]));
}
#endif
