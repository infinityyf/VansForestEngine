// This software contains source code provided by NVIDIA Corporation.
#ifdef PT_SHARC_UPDATE
#define SHARC_UPDATE 1
#else
#define SHARC_UPDATE 0
#endif
#ifdef PT_SHARC_QUERY
#define SHARC_QUERY 1
#else
#define SHARC_QUERY 0
#endif
#define SHARC_BLEND_ADJACENT_LEVELS 0
#define SHARC_MATERIAL_DEMODULATION 1
#define SHARC_SAMPLE_NUM_THRESHOLD 8
#include "../../../External/SHARC/Include/SharcCommon.h"

struct PTSharcParams
{
    float4 cameraScale;
    uint4 counts; // capacity, downscale, accumulation, eviction
};
[[vk::binding(45,0)]] RWStructuredBuffer<uint64_t> cacheKeys;
[[vk::binding(46,0)]] RWStructuredBuffer<SharcAccumulationData> cacheSums;
[[vk::binding(47,0)]] RWStructuredBuffer<SharcPackedData> cacheValues;
[[vk::binding(48,0)]] RWStructuredBuffer<uint> cacheStats;
[[vk::binding(49,0)]] ConstantBuffer<PTSharcParams> cacheFrame;

SharcParameters PTCacheParameters()
{
    SharcParameters p;
    p.hashGridParameters.cameraPosition = cacheFrame.cameraScale.xyz;
    p.hashGridParameters.logarithmBase = SHARC_GRID_LOGARITHM_BASE;
    p.hashGridParameters.sceneScale = cacheFrame.cameraScale.w;
    p.hashGridParameters.levelBias = 0;
    p.hashGridData.capacity = cacheFrame.counts.x;
    p.hashGridData.hashEntriesBuffer = cacheKeys;
    p.radianceScale = 4096;
    p.accumulationBuffer = cacheSums;
    p.resolvedBuffer = cacheValues;
    return p;
}
#ifndef PT_SHARC_RESOLVE
bool PTCacheSurface(PTInstanceGPU data, PTMaterial m, uint medium)
{
    return medium==~0u && data.geometry.x!=~0u && data.toPrevious[3][3]>=0 &&
        !(data.geometry.z & (PT_SKIN|PT_SUBSURFACE|PT_GLASS|PT_CLOTH|PT_HAIR|PT_GRASS|PT_TREE|PT_LEAF|PT_ALPHA)) &&
        m.roughness>=.45 && m.metallic<.25;
}
SharcHitData PTCacheHit(PTHit hit, PTMaterial m)
{
    SharcHitData d;
    d.positionWorld = hit.position;
    d.normalWorld = hit.geometricNormal;
    d.materialDemodulation = max(.05,m.baseColor);
    return d;
}
#endif
