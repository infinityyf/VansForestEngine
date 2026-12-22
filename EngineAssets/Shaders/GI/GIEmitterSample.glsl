#ifndef GI_EMITTER_SAMPLE_INCLUDED
#define GI_EMITTER_SAMPLE_INCLUDED
// Two sparse samples per admitted probe. RGB already includes solid angle and visibility.
// The last half stores a 1-based source and a 5-bit blend, exactly representable in fp16.
uvec4 GI_PackEmitter(vec3 direction, float distanceToHit, vec3 integral, uint code)
{
    return uvec4(packHalf2x16(direction.xy),packHalf2x16(vec2(direction.z,distanceToHit)),
        packHalf2x16(integral.xy),packHalf2x16(vec2(integral.z,float(code))));
}
vec3 GI_EmitterDirection(uvec4 data)
{
    return normalize(vec3(unpackHalf2x16(data.x),unpackHalf2x16(data.y).x));
}
vec3 GI_EmitterIntegral(uvec4 data)
{
    return vec3(unpackHalf2x16(data.z),unpackHalf2x16(data.w).x);
}
uint GI_EmitterCode(uvec4 data) { return uint(unpackHalf2x16(data.w).y); }
float GI_EmitterFraction(uint code) { return float(code&31u)/31.0; }
#endif
