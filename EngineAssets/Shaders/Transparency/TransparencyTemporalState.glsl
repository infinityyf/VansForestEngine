#ifndef VANS_TRANSPARENCY_TEMPORAL_STATE_GLSL
#define VANS_TRANSPARENCY_TEMPORAL_STATE_GLSL
#include "TransparencyRecordLayout.h"
// The background starts with unit contribution. Each nearer surface attenuates
// that contribution before competing with it; depth ties keep the nearer key.
const uint TRANSPARENCY_TEMPORAL_SELECTED = 0x80000000u;
struct TransparencyTemporalState
{
    float depth;
    vec2 motion;
    float dominantWeight;
    uint policy;
    float coverage;
    float reactive;
};
TransparencyTemporalState TransparencyIdentityTemporalState()
{ return TransparencyTemporalState(1.0,vec2(0.0),1.0,0u,0.0,0.0); }
void TransparencyPackTemporalState(TransparencyTemporalState state,out uvec4 geometry,out uvec2 masks)
{
    geometry=uvec4(floatBitsToUint(state.depth),packHalf2x16(state.motion),floatBitsToUint(state.dominantWeight),state.policy);
    masks=floatBitsToUint(vec2(state.coverage,state.reactive));
}
TransparencyTemporalState TransparencyUnpackTemporalState(uvec4 geometry,uvec2 masks)
{
    return TransparencyTemporalState(uintBitsToFloat(geometry.x),unpackHalf2x16(geometry.y),
        uintBitsToFloat(geometry.z),geometry.w,uintBitsToFloat(masks.x),uintBitsToFloat(masks.y));
}
void TransparencyAccumulateTemporalSurface(inout TransparencyTemporalState state,VansTransparencySurfaceRecordGPU record)
{
    float coverage=clamp(unpackHalf2x16(record.radianceBAndCoverage).y,0.0,1.0);
    float retention=1.0-coverage;
    bool valid=(record.motionValidityAndPolicy&VANS_TRANSPARENCY_MOTION_VALID)!=0u;
    bool refractive=(record.motionValidityAndPolicy&(VANS_TRANSPARENCY_MOTION_REFRACTIVE|VANS_TRANSPARENCY_MOTION_UNSTABLE))!=0u;
    state.coverage=coverage+retention*state.coverage;
    state.reactive=((!valid || refractive) ? coverage : 0.0)+retention*state.reactive;
    state.dominantWeight*=retention;
    if(coverage>0.0 && coverage>=state.dominantWeight)
    {
        state.depth=uintBitsToFloat(record.orderedDepth);
        state.motion=unpackHalf2x16(record.motionXY);
        state.dominantWeight=coverage;
        state.policy=record.motionValidityAndPolicy|TRANSPARENCY_TEMPORAL_SELECTED;
    }
}
#endif
