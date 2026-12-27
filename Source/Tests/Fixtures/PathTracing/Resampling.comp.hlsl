// This software contains source code provided by NVIDIA Corporation.
#include "Rtxdi/DI/Reservoir.hlsli"
#define NRC_USE_CUSTOM_BUFFER_ACCESSORS 1
#define NRC_RW_STRUCTURED_BUFFER(T) RWStructuredBuffer<T>
#include "NrcHelpers.hlsli"

struct Parameters
{
    uint count;
    uint candidates;
    float scale;
    uint reserved;
};
[[vk::push_constant]] ConstantBuffer<Parameters> parameters;
[[vk::binding(0, 0)]] RWStructuredBuffer<float4> output;

[numthreads(64, 1, 1)]
void main(uint3 thread : SV_DispatchThreadID)
{
    if (thread.x >= parameters.count) return;
    RTXDI_DIReservoir reservoir = RTXDI_EmptyDIReservoir();
    for (uint candidate = 0; candidate < parameters.candidates; ++candidate)
    {
        float target = (candidate + 1) * parameters.scale;
        float random = frac((thread.x + 0.5) * 0.61803398875 + candidate * 0.41421356237);
        RTXDI_StreamSample(reservoir, candidate, float2(0.25, 0.75), random,
            target, float(parameters.candidates));
    }
    RTXDI_FinalizeResampling(reservoir, 1.0, parameters.candidates);
    RTXDI_DIReservoir empty = RTXDI_EmptyDIReservoir();
    RTXDI_FinalizeResampling(empty, 1.0, 0.0);
    NrcConstants nrcConstants = (NrcConstants)0;
    nrcConstants.scenePosScale = float3(0.5, 0.25, 0.125);
    nrcConstants.scenePosBias = float3(0.25, 0.5, 0.75);
    NrcEncodedPosition encoded = NrcEncodePosition(float3(parameters.scale, 2, 3), nrcConstants);
    output[thread.x] = float4(reservoir.targetPdf * RTXDI_GetDIReservoirInvPdf(reservoir),
        reservoir.M, RTXDI_GetDIReservoirLightIndex(reservoir), empty.weightSum + encoded.x);
}
