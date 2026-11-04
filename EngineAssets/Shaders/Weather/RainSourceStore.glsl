#ifndef VANS_RAIN_SOURCE_STORE_GLSL
#define VANS_RAIN_SOURCE_STORE_GLSL
#include "../Transparency/TransparencyRetained.glsl"
#include "../Transparency/TransparencyRainData.glsl"
#include "RainCaptureParameters.glsl"
bool RainSourceRadiance(vec3 value,out uvec2 packed)
{
    packed=uvec2(0u);
    if (!TransparencyNonnegativeFinite(value) || any(greaterThan(value,vec3(65504.0))))
    { atomicOr(transparencyMetadata[rainTransport.header.stateOffset+2u],4u);return false; }
    packed=uvec2(packHalf2x16(value.rg),packHalf2x16(vec2(value.b,0.0)));
    return true;
}
void RainStoreStreakSource(uvec2 key,vec3 radiance,float transmittance)
{
    // Helper invocation 的原子返回值未定义，不能进入基于返回值的 CAS 循环。
    // 在原 BSDF/纹理导数完成后排除它，不改变任何实际覆盖片元的着色。
    if (gl_HelperInvocation) return;
    uvec2 packed;if(!RainSourceRadiance(radiance,packed)) return;
    uint pixel=uint(gl_FragCoord.y)*rainTransport.header.width+uint(gl_FragCoord.x);
    uint base=rainTransport.header.streakKeyOffset+pixel*VANS_TRANSPARENCY_RAIN_STREAK_KEY_PAIRS;
    transparencyFrontKeys[base]=key;
    transparencyFrontKeys[base+1u]=uvec2(packed.x,packHalf2x16(vec2(radiance.b,transmittance)));
    atomicAdd(transparencyMetadata[rainTransport.header.stateOffset+3u],1u);
}
void RainStoreSplashSource(uvec2 key,vec3 radiance,float coverage)
{
    if (gl_HelperInvocation) return;
    uvec2 packed;if(!RainSourceRadiance(radiance,packed)) return;
    uint pixel=uint(gl_FragCoord.y)*rainTransport.header.width+uint(gl_FragCoord.x);
    if(rainCapture.sourceMode==VANS_TRANSPARENCY_RAIN_SOURCE_CACHE)
    {
        uint node=RainReserveSplash();if(node==VANS_TRANSPARENCY_EMPTY_KEY) return;
        uint base=rainTransport.header.nodeOffset+node*VANS_TRANSPARENCY_RAIN_SPLASH_NODE_WORDS;
        transparencyMetadata[base]=key.x;transparencyMetadata[base+1u]=key.y;
        transparencyMetadata[base+2u]=packed.x;
        transparencyMetadata[base+3u]=packHalf2x16(vec2(radiance.b,coverage));
        transparencyMetadata[base+4u]=atomicExchange(transparencyMetadata[rainTransport.header.headOffset+pixel],node);
        return;
    }
    // Match the exact packed source in the complete cache, including pressure
    // rerasterization. No fragment is dropped when the cache fills.
    radiance=vec3(unpackHalf2x16(packed.x),unpackHalf2x16(packed.y).x);
    if(rainCapture.sourceMode==VANS_TRANSPARENCY_RAIN_SOURCE_BACKGROUND)
    {
        uvec2 local=uvec2(gl_FragCoord.xy)-uvec2(rainCapture.x,rainCapture.y);
        uint index=local.y*rainCapture.width+local.x;
        if(index>=rainTransport.header.backgroundPixelCapacity)
        { atomicOr(transparencyMetadata[rainTransport.header.stateOffset+2u],32u);return; }
        uint base=rainTransport.header.nodeOffset+index*3u;
        for(uint i=0u;i<3u;++i) RainAtomicAdd(base+i,radiance[i]);
        return;
    }
    uint node=transparencyMetadata[rainTransport.header.headOffset+pixel];
    for(uint visited=0u;node!=VANS_TRANSPARENCY_EMPTY_KEY && visited<rainTransport.header.inverseNodeCapacity;++visited)
    {
        if(node>=rainTransport.header.inverseNodeCapacity) break;
        uint base=rainTransport.header.inverseNodeOffset+node*VANS_TRANSPARENCY_RAIN_INVERSE_NODE_WORDS;
        uint center=transparencyMetadata[base];float weight=uintBitsToFloat(transparencyMetadata[base+1u]);
        uvec2 coordinate=uvec2(center%rainTransport.header.width,center/rainTransport.header.width);
        TransparencyRetainedRange range=TransparencyGetRetainedRange(coordinate);
        if(range.status==TRANSPARENCY_RANGE_COMPLETE)
        for(uint layer=0u;layer<range.frontCount+range.protectedCount;++layer)
        {
            uint slot=TransparencyRetainedSlot(range,layer);
            if(!TransparencyKeyLess(key,uvec2(transparencyRecords[slot].orderedDepth,transparencyRecords[slot].stableToken))) continue;
            uint target=rainTransport.header.prefixOffset+slot*rainTransport.header.prefixStride;
            for(uint i=0u;i<3u;++i) RainAtomicAdd(target+i,radiance[i]*weight);
        }
        node=transparencyMetadata[base+2u];
    }
    if(node!=VANS_TRANSPARENCY_EMPTY_KEY) atomicOr(transparencyMetadata[rainTransport.header.stateOffset+2u],8u);
}
#endif
