#ifndef VANS_TRANSPARENCY_COMPACT_GLSL
#define VANS_TRANSPARENCY_COMPACT_GLSL
#include "TransparencyMetadata.glsl"
#include "TransparencyTransport.glsl"

// Overflow borrows the unused ends of the two packed buffers. No extra descriptor.
// Two depth winners, two FP16 transports, then tail L, weight, optical depth and hair weight.
const uint CompactWords = VANS_TRANSPARENCY_COMPACT_WORDS;
const uint CompactTileWords = CompactWords * VANS_TRANSPARENCY_TILE_SIZE * VANS_TRANSPARENCY_TILE_SIZE;
const uint CompactRecordBit = 0x40000000u;
layout(std430, set=VANS_TRANSPARENCY_SET, binding=VANS_TRANSPARENCY_BINDING_RECORDS) buffer CompactRecords
{
    uint compactRecords[];
};

// If even compact pages exceed the whole pool, the same storage is reused by scissored windows.
uint CompactPixel(uint page, uvec2 pixel, VansTransparencyCaptureParamsGPU frame)
{
    if (frame.rank == VANS_TRANSPARENCY_EMPTY_KEY)
    {
        if (page != VANS_TRANSPARENCY_OVERFLOW_PAGE) return VANS_TRANSPARENCY_EMPTY_KEY;
        uvec2 p = pixel - uvec2(frame.mediaQueryX,frame.mediaQueryY);
        return 0xc0000000u | ((p.y*frame.mediaQueryWidth + p.x)*CompactWords);
    }
    if (!TransparencyCompactPage(page)) return VANS_TRANSPARENCY_EMPTY_KEY;
    uvec2 local = pixel % VANS_TRANSPARENCY_TILE_SIZE;
    return page + CompactWords * (local.y * VANS_TRANSPARENCY_TILE_SIZE + local.x);
}

uint CompactRead(uint address)
{
    uint i = address & 0x3fffffffu;
    return (address & CompactRecordBit) != 0u ? compactRecords[i] : transparencyMetadata[i];
}

void CompactWrite(uint address, uint value)
{
    uint i = address & 0x3fffffffu;
    if ((address & CompactRecordBit) != 0u) compactRecords[i] = value;
    else transparencyMetadata[i] = value;
}

uint CompactCompareSwap(uint address, uint expected, uint value)
{
    uint i = address & 0x3fffffffu;
    if ((address & CompactRecordBit) != 0u) return atomicCompSwap(compactRecords[i], expected, value);
    return atomicCompSwap(transparencyMetadata[i], expected, value);
}

void CompactAdd(uint address, float value)
{
    if (value == 0.0) return;
    uint old = 0u;
    for (;;)
    {
        uint observed = CompactCompareSwap(address,old,floatBitsToUint(uintBitsToFloat(old) + value));
        if (observed == old) break;
        old = observed;
    }
}

void CompactCapture(uint base, uint depth, TransparencyTransport surface, float hair)
{
    // Claim an exact depth once. Equal-depth fragments can fill both slots.
    for (uint layer = 0u; layer < 2u; ++layer)
    {
        if (CompactCompareSwap(base+layer,depth,depth | 0x80000000u) != depth) continue;
        uint p = base + 2u + layer * 4u;
        CompactWrite(p,packHalf2x16(surface.radiance.rg));
        CompactWrite(p+1u,packHalf2x16(vec2(surface.radiance.b,hair)));
        CompactWrite(p+2u,packHalf2x16(surface.transmittance.rg));
        CompactWrite(p+3u,packHalf2x16(vec2(surface.transmittance.b,0.0)));
        return;
    }
    float t = clamp(dot(surface.transmittance,vec3(1.0/3.0)),0.0,1.0);
    for (uint c=0u; c<3u; ++c) CompactAdd(base+10u+c,surface.radiance[c]);
    CompactAdd(base+13u,1.0-t);
    CompactAdd(base+14u,-log(max(t,1e-8)));
    CompactAdd(base+15u,hair);
}

vec4 CompactResolve(uint base, vec4 background, vec3 hairColor)
{
    vec3 sum = uintBitsToFloat(uvec3(CompactRead(base+10u),CompactRead(base+11u),CompactRead(base+12u)));
    sum += hairColor * uintBitsToFloat(CompactRead(base+15u));
    float weight = uintBitsToFloat(CompactRead(base+13u));
    float t = exp(-uintBitsToFloat(CompactRead(base+14u)));
    vec3 color = sum * (weight > 1e-5 ? (1.0-t)/weight : 1.0) + t * background.rgb;
    for (int layer=1; layer>=0; --layer)
    {
        uint key = CompactRead(base+layer);
        if ((key & 0x80000000u)==0u || key == VANS_TRANSPARENCY_EMPTY_KEY) continue;
        uint p = base + 2u + uint(layer) * 4u;
        vec2 bh = unpackHalf2x16(CompactRead(p+1u));
        vec3 L = vec3(unpackHalf2x16(CompactRead(p)),bh.x) + hairColor * bh.y;
        vec3 T = vec3(unpackHalf2x16(CompactRead(p+2u)),unpackHalf2x16(CompactRead(p+3u)).x);
        color = L + T * color;
        t *= dot(T,vec3(1.0/3.0));
    }
    return vec4(color,1.0-t*(1.0-background.a));
}
#endif
