#ifndef GI_PROBE_UPDATE_COMMON_GLSL_INCLUDED
#define GI_PROBE_UPDATE_COMMON_GLSL_INCLUDED

#include "../Common/Common.glsl"

uint GI_Hash(uint value)
{
    value ^= value >> 16u;
    value *= 0x7feb352du;
    value ^= value >> 15u;
    value *= 0x846ca68bu;
    value ^= value >> 16u;
    return value;
}

uint GI_HashCombine(uint left, uint right)
{
    return GI_Hash(left ^ (right + 0x9e3779b9u + (left << 6u) + (left >> 2u)));
}

float GI_Hash01(uint value)
{
    return float(GI_Hash(value)) * (1.0 / 4294967296.0);
}

#include "GIProbeSampling.glsl"


#endif
