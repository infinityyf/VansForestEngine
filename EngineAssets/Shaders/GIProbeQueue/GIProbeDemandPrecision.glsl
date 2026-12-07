#ifndef GI_PROBE_DEMAND_PRECISION_GLSL
#define GI_PROBE_DEMAND_PRECISION_GLSL
struct GIProbeDemandPrecision { float spacing; uint levels; };
GIProbeDemandPrecision GI_MakeDemandPrecision(float minimum,float level)
{
    uint levels=0u;
    // This is an aggregation work bound. Other levels retain the direct request path.
    if(level>=0.0 && level<32.0)levels=1u<<uint(level);
    return GIProbeDemandPrecision(minimum*exp2(level),levels);
}
vec2 GI_DemandPrecisionRange(uint levels,float minimum)
{
    // A published hash key always has a nonzero level set after the group barrier.
    return vec2(minimum*exp2(float(findLSB(levels))),minimum*exp2(float(findMSB(levels))));
}
#endif
