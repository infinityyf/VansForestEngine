#ifndef VANS_TRANSPARENCY_RESOLVE_STATE_GLSL
#define VANS_TRANSPARENCY_RESOLVE_STATE_GLSL
#include "TransparencyCapture.glsl"
#include "TransparencyTemporalState.glsl"
const uint TRANSPARENCY_RESOLVE_ACTIVE=1u;
const uint TRANSPARENCY_RESOLVE_COMPLETE=2u;
const uint TRANSPARENCY_RESOLVE_GENERAL=4u;
struct TransparencyResolveState { vec3 radiance; float alphaRetention; uint flags; TransparencyTemporalState temporal; };
TransparencyResolveState TransparencyIdentityResolveState()
{ return TransparencyResolveState(vec3(0.0),1.0,0u,TransparencyIdentityTemporalState()); }
TransparencyResolveState TransparencyLoadResolveState(uint base)
{
    return TransparencyResolveState(
        uintBitsToFloat(uvec3(transparencyMetadata[base],transparencyMetadata[base+1u],transparencyMetadata[base+2u])),
        uintBitsToFloat(transparencyMetadata[base+3u]),transparencyMetadata[base+VANS_TRANSPARENCY_RESOLVE_FLAGS_WORD],
        TransparencyUnpackTemporalState(uvec4(transparencyMetadata[base+9u],transparencyMetadata[base+10u],
            transparencyMetadata[base+11u],transparencyMetadata[base+12u]),
            uvec2(transparencyMetadata[base+13u],transparencyMetadata[base+14u])));
}
void TransparencyStoreResolveState(uint base,TransparencyResolveState state,vec4 resolvedColor)
{
    uvec4 c=floatBitsToUint(vec4(state.radiance,state.alphaRetention));
    transparencyMetadata[base]=c.x;transparencyMetadata[base+1u]=c.y;
    transparencyMetadata[base+2u]=c.z;transparencyMetadata[base+3u]=c.w;
    transparencyMetadata[base+VANS_TRANSPARENCY_RESOLVE_FLAGS_WORD]=state.flags;
    uvec4 b=floatBitsToUint(resolvedColor);
    transparencyMetadata[base+5u]=b.x;transparencyMetadata[base+6u]=b.y;
    transparencyMetadata[base+7u]=b.z;transparencyMetadata[base+8u]=b.w;
    uvec4 geometry;uvec2 masks;
    TransparencyPackTemporalState(state.temporal,geometry,masks);
    transparencyMetadata[base+9u]=geometry.x;transparencyMetadata[base+10u]=geometry.y;
    transparencyMetadata[base+11u]=geometry.z;transparencyMetadata[base+12u]=geometry.w;
    transparencyMetadata[base+13u]=masks.x;transparencyMetadata[base+14u]=masks.y;
}
vec4 TransparencyLoadResolvedColor(uint base)
{
    return uintBitsToFloat(uvec4(transparencyMetadata[base+5u],transparencyMetadata[base+6u],
        transparencyMetadata[base+7u],transparencyMetadata[base+8u]));
}
#endif
