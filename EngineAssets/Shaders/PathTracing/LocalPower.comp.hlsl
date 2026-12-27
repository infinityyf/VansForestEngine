#define PT_WITH_REGIR
[[vk::binding(33,0)]] RWStructuredBuffer<float4> lightVolumes;
#include "LightPower.comp.hlsl"
