#include "PathTracingReGIR.hlsli"

struct Lookup { uint firstLight, count, slots, seed; };
[[vk::push_constant]] ConstantBuffer<Lookup> input;
[numthreads(64,1,1)]
void main(uint lane : SV_GroupIndex)
{
    // A tagged central cell distinguishes a successful lookup from a uniform draw.
    proposals[lane] = uint2(input.firstLight,asuint(17.0));
    DeviceMemoryBarrierWithGroupSync();
    RTXDI_LightBufferRegion local = {input.firstLight,input.count,0,0};
    float3 position = lightVolumes[input.firstLight].xyz;
    float u = (lane+.5)/64.0;
    uint index;
    float weight;
    PTSampleLocalLight(0,0,u,local,index,weight);
    proposals[64+lane] = uint2(index,asuint(weight));
    PTSampleLocalLight(position*100,0,u,local,index,weight);
    proposals[128+lane] = uint2(index,asuint(weight));
    local.numLights = 0;
    PTSampleLocalLight(0,0,u,local,index,weight);
    proposals[192+lane] = uint2(index,asuint(weight));
}
