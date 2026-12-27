#include "PathTracingReGIR.hlsli"

struct ReGIRBuild { uint firstLight, count, slots, seed; };
[[vk::push_constant]] ConstantBuffer<ReGIRBuild> build;
[numthreads(64,1,1)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint slot = id.x;
    if (slot >= build.slots) return;
    if (!build.count) { proposals[slot] = 0; return; }
    RTXDI_LightBufferRegion local = {build.firstLight,build.count,0,0};
    RTXDI_RandomSamplerState rng = RTXDI_InitRandomSampler(uint2(slot & 65535, slot >> 16),build.seed,0);
    RTXDI_RandomSamplerState coherent = rng;
    RTXDI_PresampleLocalLightsForReGIR(rng,coherent,slot,local,(RTXDI_RISBufferSegmentParameters)0,grids[0]);
}
