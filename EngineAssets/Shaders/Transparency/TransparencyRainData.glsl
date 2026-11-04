#ifndef VANS_TRANSPARENCY_RAIN_DATA_GLSL
#define VANS_TRANSPARENCY_RAIN_DATA_GLSL
#include "TransparencyRainParameters.glsl"
#include "TransparencyTransport.glsl"
#include "TransparencySelection.glsl"
struct RainStreakSource { uvec2 key; vec3 radiance; float transmittance; };
RainStreakSource RainReadStreak(uint pixel)
{
    uint base=rainTransport.header.streakKeyOffset+pixel*VANS_TRANSPARENCY_RAIN_STREAK_KEY_PAIRS;
    uvec2 key=transparencyFrontKeys[base];
    if (key.x==VANS_TRANSPARENCY_EMPTY_KEY) return RainStreakSource(key,vec3(0.0),1.0);
    vec2 bt=unpackHalf2x16(transparencyFrontKeys[base+1u].y);
    return RainStreakSource(key,vec3(unpackHalf2x16(transparencyFrontKeys[base+1u].x),bt.x),bt.y);
}
vec3 RainReadSplashRadiance(uint node)
{
    uint base=rainTransport.header.nodeOffset+node*VANS_TRANSPARENCY_RAIN_SPLASH_NODE_WORDS;
    return vec3(unpackHalf2x16(transparencyMetadata[base+2u]),unpackHalf2x16(transparencyMetadata[base+3u]).x);
}
// Original Rain is a camera-domain cumulative source: splash radiance is
// additive and does not receive a second streak extinction. World visibility
// is applied through this prefix; no compensating material/shading path.
TransparencyTransport RainReadSourcePrefix(uint pixel,uvec2 cut,bool splashes)
{
    RainStreakSource streak=RainReadStreak(pixel);
    bool before=streak.key.x!=VANS_TRANSPARENCY_EMPTY_KEY && TransparencyKeyLess(streak.key,cut);
    TransparencyTransport result=TransparencyTransport(before?streak.radiance:vec3(0.0),vec3(before?streak.transmittance:1.0));
    if (!splashes) return result;
    uint node=transparencyMetadata[rainTransport.header.headOffset+pixel];
    for (uint visited=0u;node!=VANS_TRANSPARENCY_EMPTY_KEY && visited<512u;++visited)
    {
        if (node>=rainTransport.header.nodeCapacity) break;
        uint base=rainTransport.header.nodeOffset+node*VANS_TRANSPARENCY_RAIN_SPLASH_NODE_WORDS;
        if (TransparencyKeyLess(uvec2(transparencyMetadata[base],transparencyMetadata[base+1u]),cut))
            result.radiance+=RainReadSplashRadiance(node);
        // 分配节点与发布表头是两个独立原子操作；并发片元可以按任意
        // 节点编号顺序发布。只按链尾/容量/实例上界终止，不能假定编号递减。
        node=transparencyMetadata[base+4u];
    }
    if (node!=VANS_TRANSPARENCY_EMPTY_KEY)
        atomicOr(transparencyMetadata[rainTransport.header.stateOffset+2u],1u);
    return result;
}
void RainAtomicAdd(uint address,float value)
{
    uint previous=transparencyMetadata[address];
    for (;;)
    {
        uint observed=atomicCompSwap(transparencyMetadata[address],previous,floatBitsToUint(uintBitsToFloat(previous)+value));
        if (observed==previous) return;
        previous=observed;
    }
}
uint RainReserveSplash()
{
    uint address=rainTransport.header.stateOffset;
    uint previous=transparencyMetadata[address];
    while (previous<rainTransport.header.nodeCapacity)
    {
        uint observed=atomicCompSwap(transparencyMetadata[address],previous,previous+1u);
        if (observed==previous) return previous;
        previous=observed;
    }
    atomicOr(transparencyMetadata[address+1u],1u);
    return VANS_TRANSPARENCY_EMPTY_KEY;
}
TransparencyTransport RainReadFilteredPrefix(uint slot)
{
    uint base=rainTransport.header.prefixOffset+slot*rainTransport.header.prefixStride;
    return TransparencyTransport(uintBitsToFloat(uvec3(transparencyMetadata[base],transparencyMetadata[base+1u],
        transparencyMetadata[base+2u])),vec3(uintBitsToFloat(transparencyMetadata[base+3u])));
}
#endif
