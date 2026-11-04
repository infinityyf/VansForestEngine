#ifndef VANS_TRANSPARENCY_RESOLVE_STATE_GLSL
#define VANS_TRANSPARENCY_RESOLVE_STATE_GLSL
#include "TransparencyCapture.glsl"
#include "TransparencyTemporalState.glsl"
const uint TRANSPARENCY_RESOLVE_ACTIVE=1u;
const uint TRANSPARENCY_RESOLVE_COMPLETE=2u;
const uint TRANSPARENCY_RESOLVE_GENERAL=4u;
struct TransparencyResolveState { TransparencyTransport transport; float alphaRetention; uint flags; TransparencyTemporalState temporal; };
TransparencyResolveState TransparencyIdentityResolveState()
{ return TransparencyResolveState(TransparencyIdentity(),1.0,0u,TransparencyIdentityTemporalState()); }
TransparencyResolveState TransparencyLoadResolveState(uint base)
{
    return TransparencyResolveState(TransparencyTransport(
        uintBitsToFloat(uvec3(transparencyMetadata[base],transparencyMetadata[base+1u],transparencyMetadata[base+2u])),
        uintBitsToFloat(uvec3(transparencyMetadata[base+4u],transparencyMetadata[base+5u],transparencyMetadata[base+6u]))),
        uintBitsToFloat(transparencyMetadata[base+3u]),transparencyMetadata[base+7u],
        TransparencyUnpackTemporalState(uvec4(transparencyMetadata[base+12u],transparencyMetadata[base+13u],
            transparencyMetadata[base+14u],transparencyMetadata[base+15u]),
            uvec2(transparencyMetadata[base+16u],transparencyMetadata[base+17u])));
}
void TransparencyStoreResolveState(uint base,TransparencyResolveState state,vec4 resolvedColor)
{
    uvec4 c=floatBitsToUint(vec4(state.transport.radiance,state.alphaRetention));
    uvec3 t=floatBitsToUint(state.transport.transmittance);
    transparencyMetadata[base]=c.x;transparencyMetadata[base+1u]=c.y;
    transparencyMetadata[base+2u]=c.z;transparencyMetadata[base+3u]=c.w;
    transparencyMetadata[base+4u]=t.x;transparencyMetadata[base+5u]=t.y;
    transparencyMetadata[base+6u]=t.z;transparencyMetadata[base+7u]=state.flags;
    uvec4 b=floatBitsToUint(resolvedColor);
    transparencyMetadata[base+8u]=b.x;transparencyMetadata[base+9u]=b.y;
    transparencyMetadata[base+10u]=b.z;transparencyMetadata[base+11u]=b.w;
    uvec4 geometry;uvec2 masks;
    TransparencyPackTemporalState(state.temporal,geometry,masks);
    transparencyMetadata[base+12u]=geometry.x;transparencyMetadata[base+13u]=geometry.y;
    transparencyMetadata[base+14u]=geometry.z;transparencyMetadata[base+15u]=geometry.w;
    transparencyMetadata[base+16u]=masks.x;transparencyMetadata[base+17u]=masks.y;
}
vec4 TransparencyLoadResolvedColor(uint base)
{
    return uintBitsToFloat(uvec4(transparencyMetadata[base+8u],transparencyMetadata[base+9u],
        transparencyMetadata[base+10u],transparencyMetadata[base+11u]));
}
#endif
