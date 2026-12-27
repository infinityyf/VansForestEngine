// This software contains source code provided by NVIDIA Corporation.
// The light table and proposals use the same dense index, including triangle lights.
#define RTXDI_ENABLE_PRESAMPLING 1
#define RTXDI_REGIR_MODE RTXDI_REGIR_ONION
#include "Rtxdi/ReGIR/ReGIRParameters.h"
#include "Rtxdi/Utils/RandomSamplerState.hlsli"

[[vk::binding(32,0)]] StructuredBuffer<ReGIR_Parameters> grids;
[[vk::binding(33,0)]] StructuredBuffer<float4> lightVolumes; // centroid xyz, estimated power
[[vk::binding(34,0)]] RWStructuredBuffer<uint2> proposals;
#define RTXDI_RIS_BUFFER proposals

// The RAB carries a dense index, so compact light storage would duplicate the scene table.
typedef uint RAB_LightInfo;
uint RAB_EmptyLightInfo() { return 0; }
uint RAB_LoadLightInfo(uint index, bool previous) { return index; }
bool RAB_StoreCompactLightInfo(uint slot, uint light) { return false; }
uint RAB_LoadCompactLightInfo(uint slot) { return proposals[slot].x; }

float RAB_GetLightTargetPdfForVolume(uint light, float3 center, float radius)
{
    float4 volume = lightVolumes[light];
    float3 d = volume.xyz - center;
    // A texel or emitter centroid can be dark while the actual sampled light is bright.
    // Keep every local proposal supported and bound near-field weights by the cell radius.
    return max(volume.w,1e-6) / max(dot(d,d),radius*radius);
}
#include "Rtxdi/LightSampling/PresamplingFunctions.hlsli"

// Path vertices outside the onion use a fresh, full-support uniform draw.
// The weight returned by RTXDI is an estimator weight, not a discrete PDF.
RTXDI_LocalLightSelectionContext PTLocalContext(float3 world, float3 jitter, RTXDI_LightBufferRegion region)
{
    ReGIR_Parameters grid = grids[0];
    int cell = RTXDI_ReGIR_WorldPosToCellIndex(grid,world+jitter*RTXDI_ReGIR_GetJitterScale(grid,world));
    uint count, stride;
    proposals.GetDimensions(count, stride);
    uint offset = grid.commonParams.risBufferOffset + uint(cell)*grid.commonParams.lightsPerCell;
    // An azimuth rounded to 2*pi at the last ring can produce a one-past-end cell.
    if (cell < 0 || offset >= count) return RTXDI_InitializeLocalLightSelectionContextUniform(region);
    RTXDI_RISTileInfo tile;
    tile.risTileOffset = offset;
    tile.risTileSize = grid.commonParams.lightsPerCell;
    return RTXDI_InitializeLocalLightSelectionContextRIS(tile);
}
void PTSampleLocalLight(float3 world, float3 jitter, float sample, RTXDI_LightBufferRegion region,
    out uint index, out float weight)
{
    index = 0; weight = 0.0;
    if (!region.numLights) return;
    RAB_LightInfo light;
    RTXDI_SelectNextLocalLight(PTLocalContext(world,jitter,region),sample,light,index,weight);
}
